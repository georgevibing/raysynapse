// Unit tests for the ./dev launcher. A fake host supplies files, PATH and
// processes, so no build, player, browser or GPU ever starts.
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
import path from "node:path";
import {test} from "node:test";
import {
  DevError, TARGETS, buildUrl, commandSpec, describeExit, envGet, execute, findExecutable,
  formatCommand, main, parseCommandLine, planRun, probeTools, queryFromExtras, readMakeTargets, serverCommand,
} from "./dev.mjs";

const repo = path.resolve(import.meta.dirname, "..");
const MAKEFILE = readFileSync(path.join(repo, "Makefile"), "utf8");
// An older checkout without the game and Relay targets.
const OLD_MAKEFILE = MAKEFILE.split(/\r?\n/).filter(line => !/^(?:game|relay)(?:-web)?:/.test(line)).join("\n");
const STATION = "out/night-line/night-line.pack";
const RIGS = ["out/relay-models/relay.rig", "out/relay-models/spare.rig"];

const WIN_TOOLS = "C:\\tools";
const NATIVE = ["make", "cmake", "ctest", "ninja", "slangc", "cl"];
const WEB = ["make", "cmake", "ninja", "slangc"];

function fakeHost({platform = "win32", files = [], tools = [], env = {}, makefile = MAKEFILE, vs = null, run, reservePort} = {}) {
  const win = platform === "win32";
  const p = win ? path.win32 : path.posix;
  const root = win ? "C:\\rs" : "/rs";
  const key = f => win ? f.toLowerCase() : f;
  const known = new Set();
  for (const f of files) known.add(key(p.isAbsolute(f) ? f : p.join(root, ...f.split("/"))));
  const toolDir = win ? WIN_TOOLS : "/usr/bin";
  for (const t of tools) known.add(key(p.join(toolDir, t.includes(".") || !win ? t : t + ".exe")));
  const runs = [], output = [], errors = [];
  return {
    platform, path: p, root, color: false,
    env: {PATH: toolDir, ...(win ? {PATHEXT: ".COM;.EXE;.BAT;.CMD;.JS"} : {}), ...env},
    execPath: win ? "C:\\node\\node.exe" : "/usr/bin/node",
    nodeVersion: "24.11.0",
    isFile: f => known.has(key(f)),
    isExecutable: f => known.has(key(f)),
    mtime: f => known.has(key(f)) ? new Date(2026, 11, 17, 21, 4) : null,
    readText(f) {
      if (key(f) === key(p.join(root, "Makefile")) && makefile !== null) return makefile;
      throw Object.assign(new Error("missing"), {code: "ENOENT"});
    },
    findVisualStudio: () => vs,
    reservePort: reservePort ?? (async port => port || 49152),
    run: run ?? (async spec => {
      runs.push(spec);
      return {code: 0, signal: null, interrupted: false};
    }),
    out: text => output.push(text),
    err: text => errors.push(text),
    runs, output, errors,
  };
}

const devShell = {INCLUDE: "C:\\VS\\include", VSCMD_ARG_TGT_ARCH: "x64"};
const request = (...argv) => parseCommandLine(argv);
const plan = (host, ...argv) => planRun(parseCommandLine(argv), host);
const throwsDev = (fn, pattern, code) => assert.throws(fn, error => {
  assert.ok(error instanceof DevError, error.stack);
  assert.match(error.message + "\n" + error.hint.join("\n"), pattern);
  if (code !== undefined) assert.equal(error.code, code);
  return true;
});

// ---------- option parsing ----------

test("parses players, aliases, flags and extra arguments", () => {
  const r = request("fire", "--no-build", "--", "--wind", "0.8");
  assert.equal(r.command, "run");
  assert.equal(r.target, "fire");
  assert.equal(r.noBuild, true);
  assert.deepEqual(r.extra, ["--wind", "0.8"]);
  assert.equal(request("coal").target, "fire");
  assert.equal(request("Orrery").target, "cosmos");
  assert.equal(request("lab").target, "particles");
  assert.equal(request("tidal-relay").target, "orbit");
  assert.equal(request("night-shift").target, "game");
  assert.equal(request("Night-Shift", "--web").target, "game");
  assert.equal(request("--web", "viewer").web, true);
  assert.equal(request().command, "help");
  assert.equal(request("list").command, "list");
  assert.equal(request("doctor", "--json").json, true);
});

test("new needs one folder, keeps its case and creates nothing on refusal", async () => {
  const parsed = request("new", "../My-Game");
  assert.equal(parsed.command, "new");
  assert.equal(parsed.folder, "../My-Game");
  throwsDev(() => request("new"), /Name a folder/, 2);
  const host = fakeHost();
  assert.equal(await main(["new", path.join(repo, "inside-the-checkout")], host), 1);
  assert.match(host.errors.join("\n"), /outside the RaySynapse checkout/);
});

test("--port accepts both spellings and implies nothing invalid", () => {
  assert.equal(request("fire", "--port", "8081").port, 8081);
  assert.equal(request("fire", "--port=0").port, 0);
  throwsDev(() => request("fire", "--port"), /needs a number/, 2);
  throwsDev(() => request("fire", "--port", "70000"), /Invalid port/, 2);
  throwsDev(() => request("fire", "--port", "80a"), /Invalid port/, 2);
  throwsDev(() => request("fire", "--port", "--web"), /Invalid port/, 2);
  throwsDev(() => request("fire", "--native", "--port", "8081"), /only applies to --web/, 2);
});

test("rejects conflicting, unknown and misplaced options with suggestions", () => {
  throwsDev(() => request("fire", "--web", "--native"), /either --web or --native/, 2);
  throwsDev(() => request("fire", "--wind", "0.8"), /Unknown option --wind[^]*after --/, 2);
  throwsDev(() => request("fire", "--nobuild"), /Did you mean --no-build/, 2);
  throwsDev(() => request("fier"), /Unknown command fier[^]*Did you mean fire/, 2);
  throwsDev(() => request("fire", "extra"), /Unexpected argument extra/, 2);
  throwsDev(() => request("list", "--no-build"), /only applies to player commands/, 2);
  throwsDev(() => request("doctor", "--", "x"), /need a player command/, 2);
  throwsDev(() => request("fire", "--web=yes"), /does not take a value/, 2);
});

test("help wins over other flags and json implies dry run", () => {
  const help = request("fire", "--web", "--help");
  assert.equal(help.command, "help");
  assert.equal(help.target, "fire");
  assert.equal(request("help", "night-line").target, "night-line");
  assert.equal(request("-h").command, "help");
  const json = request("fire", "--json");
  assert.equal(json.dryRun, true);
});

// ---------- Windows native planning ----------

test("fire on Windows in an x64 developer shell builds incrementally then launches the preset", () => {
  const host = fakeHost({tools: NATIVE, env: devShell});
  const p = plan(host, "fire", "--dry-run");
  assert.equal(p.mode, "native");
  assert.equal(p.steps.length, 1);
  assert.equal(p.steps[0].status, "build");
  assert.deepEqual(p.steps[0].command, ["C:\\tools\\make.exe", "coal", "BUILD=out"]);
  assert.deepEqual(p.run.command, ["C:\\rs\\out\\coal-native\\player\\last-coal.exe", "--hearth", "--scatter", "--refraction", "--water", "--shore"]);
  assert.deepEqual(p.notes, []);
  assert.equal(host.runs.length, 0);
});

test("fire outside a developer shell reuses an existing build and says so", () => {
  const host = fakeHost({tools: ["make", "cmake", "ctest", "ninja", "slangc"], files: ["out/coal-native/player/last-coal.exe"], vs: "C:\\VS\\2022"});
  const p = plan(host, "fire");
  assert.equal(p.steps[0].status, "reuse");
  assert.equal(p.steps[0].reason, "toolchain unavailable");
  assert.match(p.notes[0], /Toolchain unavailable \(missing MSVC x64 compiler \(cl\.exe is not on PATH\)\)/);
  assert.match(p.notes[0], /existing build out\\coal-native\\player\\last-coal\.exe from 2026-12-17 21:04/);
  assert.ok(p.notes.some(n => n.includes("Launch-VsDevShell.ps1") && n.includes("-SkipAutomaticLocation")));
  assert.ok(p.notes.some(n => n.includes("vcvars64.bat")));
});

test("fire with no tools at all still launches an existing build", () => {
  const host = fakeHost({files: ["out/coal-native/player/last-coal.exe"]});
  const p = plan(host, "fire");
  assert.equal(p.steps[0].status, "reuse");
  assert.equal(p.steps[0].command, null);
  assert.match(p.notes[0], /GNU Make, CMake, Ninja, MSVC x64 compiler/);
});

test("fire without a build or toolchain fails with recovery steps", () => {
  const host = fakeHost({tools: ["make", "cmake", "ninja"]});
  throwsDev(() => plan(host, "fire"), /toolchain is incomplete[^]*MSVC[^]*Slang[^]*CTest[^]*x64 Native Tools/, 1);
});

test("an x86 developer shell or a missing INCLUDE does not count as MSVC x64", () => {
  const x86 = fakeHost({tools: NATIVE, env: {INCLUDE: "C:\\inc", VSCMD_ARG_TGT_ARCH: "x86"}});
  assert.match(probeTools(x86).msvc.detail, /targets x86/);
  throwsDev(() => plan(x86, "fire"), /developer shell targets x86/);
  const bare = fakeHost({tools: NATIVE});
  assert.equal(probeTools(bare).msvc.ok, false);
  assert.match(probeTools(bare).msvc.detail, /INCLUDE is unset/);
});

test("a non-Ninja GENERATOR drops the Ninja requirement for native builds", () => {
  const host = fakeHost({tools: ["make", "cmake", "ctest", "slangc", "cl"], env: {...devShell, GENERATOR: "Visual Studio 17 2022"}});
  assert.equal(plan(host, "fire").steps[0].status, "build");
});

test("--no-build reuses or fails explicitly without touching make", () => {
  const built = fakeHost({files: ["out/coal-native/player/last-coal.exe"], tools: NATIVE, env: devShell});
  const p = plan(built, "fire", "--no-build");
  assert.equal(p.steps[0].status, "reuse");
  assert.match(p.steps[0].reason, /--no-build/);
  throwsDev(() => plan(fakeHost({tools: NATIVE, env: devShell}), "fire", "--no-build"), /No existing build at out\\coal-native/, 1);
});

test("--plain drops presets and extra arguments follow them", () => {
  const host = fakeHost({tools: NATIVE, env: devShell});
  assert.deepEqual(plan(host, "fire", "--plain").run.command.slice(1), []);
  assert.deepEqual(plan(host, "fire", "--", "--wind", "0.8").run.command.slice(-3), ["--shore", "--wind", "0.8"]);
  assert.deepEqual(plan(host, "fire", "--plain", "--", "--wind", "0.8").run.command.slice(1), ["--wind", "0.8"]);
});

test("forwarded arguments keep their order after fixed and preset arguments", () => {
  const host = fakeHost({tools: [...WEB, ...NATIVE, "emcmake.bat"], env: devShell, files: [STATION, ...RIGS]});
  const smoke = ["--smoke", "600", "--size", "1600x900", "--fps", "--", "--web"];
  assert.deepEqual(plan(host, "night-shift", "--", ...smoke).run.command, ["C:\\rs\\out\\game\\player\\night-shift.exe", ...smoke]);
  assert.deepEqual(plan(host, "cosmos", "--", "--single-draws", "--studio").run.command.slice(1), ["--orrery", "--single-draws", "--studio"]);
  assert.deepEqual(plan(host, "night-line", "--", "--shot-frame", "97").run.command.slice(-3), ["--studio", "--shot-frame", "97"]);
  assert.deepEqual(plan(host, "fire", "--web", "--", "particles=64", "dense").run.query.slice(-3), ["shore", "particles=64", "dense"]);
  assert.deepEqual(plan(host, "signal-crossing", "--", "--cpu").run.command.slice(1), ["--crossing", "--cpu"]);
  assert.equal(plan(host, "crossing", "--web", "--", "cpu").run.url, "http://127.0.0.1:8080/?crossing&cpu");
  assert.equal(plan(host, "game", "--web", "--", "play", "drag").run.url, "http://127.0.0.1:8080/?play&drag");
  assert.equal(plan(host, "relay", "--web", "--", "clean").run.url, "http://127.0.0.1:8080/?clean");
  throwsDev(() => plan(host, "relay", "--", "--fps"), /Relay player takes no arguments[^]*Remove --fps/, 2);
});

test("a first game or Relay build without Blender fails before make with recovery steps", () => {
  const host = fakeHost({tools: NATIVE, env: devShell});
  throwsDev(() => plan(host, "game"), /Cannot build out\\game[^]*missing Blender[^]*set BLENDER[^]*night-line\.pack on the first run/, 1);
  throwsDev(() => plan(host, "relay"), /missing Blender[^]*relay\.rig and out\\relay-models\\spare\.rig/, 1);
  const bare = fakeHost();
  throwsDev(() => plan(bare, "game"), /GNU Make[^]*MSVC[^]*Blender/, 1);
  const partial = fakeHost({tools: NATIVE, env: devShell, files: [RIGS[0]]});
  throwsDev(() => plan(partial, "relay"), /missing Blender/, 1);
});

test("prepared packs need no Blender and a first export is announced", () => {
  const ready = fakeHost({tools: NATIVE, env: devShell, files: [STATION, ...RIGS]});
  for (const name of ["game", "relay"]) {
    const p = plan(ready, name);
    assert.equal(p.steps[0].status, "build");
    assert.deepEqual(p.notes, []);
  }
  const first = plan(fakeHost({tools: NATIVE, env: {...devShell, BLENDER: "D:\\Blender\\blender.exe"}}), "relay");
  assert.equal(first.steps[0].status, "build");
  assert.match(first.notes[0], /Blender creates out\\relay-models\\relay\.rig/);
});

test("an existing game still opens when Blender is missing", () => {
  const host = fakeHost({tools: NATIVE, env: devShell, files: ["out/game/player/night-shift.exe"]});
  const p = plan(host, "game");
  assert.equal(p.steps[0].status, "reuse");
  assert.match(p.notes[0], /missing Blender/);
  assert.equal(plan(fakeHost({files: ["out/relay/player/relay.exe"]}), "relay", "--no-build").steps[0].status, "reuse");
});

test("viewer, cosmos, game and relay use their documented executables", () => {
  const host = fakeHost({tools: NATIVE, env: devShell, files: [STATION, ...RIGS]});
  assert.deepEqual(plan(host, "viewer").steps[0].command.slice(1), ["viewer", "BUILD=out"]);
  assert.deepEqual(plan(host, "viewer").run.command, ["C:\\rs\\out\\viewer\\player\\model-viewer.exe"]);
  assert.deepEqual(plan(host, "cosmos").run.command.slice(1), ["--orrery"]);
  assert.deepEqual(plan(host, "cosmos", "--plain").run.command.slice(1), ["--orrery"]);
  assert.equal(plan(host, "orbit").run.command[0], "C:\\rs\\out\\orbit\\player\\orbit.exe");
  assert.equal(plan(fakeHost({tools: [...WEB, "emcmake.bat"]}), "orbit", "--web").steps[0].target, "orbit-web");
  assert.equal(plan(host, "game").steps[0].target, "game");
  assert.equal(plan(host, "game").run.command[0], "C:\\rs\\out\\game\\player\\night-shift.exe");
  assert.equal(plan(host, "relay").run.command[0], "C:\\rs\\out\\relay\\player\\relay.exe");
});

test("night-line builds the viewer, then creates or reuses the pack", () => {
  const host = fakeHost({tools: [...NATIVE, "blender"], env: devShell});
  const p = plan(host, "night-line");
  assert.match(p.notes[0], /Blender creates out\\night-line\\night-line\.pack/);
  throwsDev(() => plan(fakeHost({tools: NATIVE, env: devShell}), "night-line"), /Cannot create the Night Line pack because Blender was not found[^]*set BLENDER/, 1);
  assert.deepEqual(p.steps.map(s => s.label), ["make viewer", "Night Line pack"]);
  assert.deepEqual(p.steps[1].command.slice(1), ["C:\\rs\\examples\\night-line\\build.mjs", "--out", "out/night-line"]);
  assert.deepEqual(p.run.command.slice(1), ["out/night-line/night-line.pack", "--stage", "examples/night-line/night-line.stage", "--studio"]);
  throwsDev(() => plan(fakeHost({files: ["out/viewer/player/model-viewer.exe"]}), "night-line", "--no-build"), /No existing Night Line pack/);
});

test("a missing make target is explicit and an existing build still runs", () => {
  const makefile = OLD_MAKEFILE;
  throwsDev(() => plan(fakeHost({tools: NATIVE, env: devShell, makefile}), "game"), /no game target[^]*make help/, 1);
  const host = fakeHost({tools: NATIVE, env: devShell, makefile, files: ["out/relay/player/relay.exe"]});
  const p = plan(host, "relay");
  assert.equal(p.steps[0].status, "reuse");
  assert.match(p.notes[0], /no relay target/);
  throwsDev(() => plan(fakeHost({makefile: null, tools: NATIVE, env: devShell}), "fire"), /Cannot read C:\\rs\\Makefile/);
});

// ---------- web planning ----------

test("fire on the web serves the coal player with the preset query", () => {
  const host = fakeHost({tools: [...WEB, "emcmake.bat"]});
  const p = plan(host, "fire", "--web", "--port", "8081");
  assert.equal(p.mode, "web");
  assert.deepEqual(p.steps[0].command.slice(1), ["coal-web", "BUILD=out"]);
  assert.equal(p.run.url, "http://127.0.0.1:8081/?hearth&scatter&refraction&water&shore");
  assert.deepEqual(p.run.command, ["C:\\node\\node.exe", "C:\\rs\\website\\serve.mjs", "8081", "C:\\rs\\out\\coal-web\\player"]);
});

test("--port alone selects the web player and extras become query options", () => {
  const host = fakeHost({tools: [...WEB, "emcmake.bat"]});
  const p = plan(host, "fire", "--port", "0", "--plain", "--", "dense", "--particles=1024", "label=a b");
  assert.equal(p.mode, "web");
  assert.equal(p.run.url, null);
  assert.deepEqual(p.run.query, ["dense", "particles=1024", "label=a%20b"]);
  assert.ok(p.notes.includes("A free port is chosen at launch."));
  throwsDev(() => queryFromExtras(["1024"]), /Cannot pass "1024"/, 2);
  throwsDev(() => queryFromExtras(["a&b"]), /Cannot pass/, 2);
});

test("viewer web uses the allowlisted viewer server and night-line installs the stage", () => {
  const host = fakeHost({tools: [...WEB, "emcmake.bat"], files: [STATION]});
  const cosmos = plan(host, "cosmos", "--web");
  assert.deepEqual(cosmos.run.command.slice(1), ["C:\\rs\\examples\\model-viewer\\serve.mjs", "C:\\rs\\out\\viewer-web\\player", "8080"]);
  assert.equal(cosmos.run.url, "http://127.0.0.1:8080/?orrery");
  const night = plan(host, "night-line", "--web");
  assert.deepEqual(night.steps[1].command.slice(-2), ["--player", "out/viewer-web/player"]);
  assert.equal(night.run.url, "http://127.0.0.1:8080/?stage");
  assert.ok(night.run.requires.some(f => f.endsWith("demo.pack")));
  const installed = fakeHost({tools: [...WEB, "emcmake.bat"], files: ["out/viewer-web/player/demo.pack", "out/viewer-web/player/demo.stage"]});
  const reused = plan(installed, "night-line", "--web");
  assert.equal(reused.steps[1].status, "reuse");
  assert.match(reused.notes[0], /Blender was not found/);
});

test("Relay uses its own server with the folder before the port", async () => {
  const host = fakeHost({tools: [...WEB, "emcmake.bat"], files: RIGS});
  const p = plan(host, "relay", "--web", "--port", "8082");
  const expected = ["C:\\node\\node.exe", "C:\\rs\\examples\\relay\\serve.mjs", "C:\\rs\\out\\relay-web\\player", "8082"];
  assert.deepEqual(p.steps[0].command.slice(1), ["relay-web", "BUILD=out"]);
  assert.deepEqual(p.run.command, expected);
  assert.deepEqual(serverCommand("relay", "C:\\rs\\out\\relay-web\\player", 8082, host), expected);
  const built = fakeHost({files: ["out/relay-web/player/index.html"]});
  assert.equal(await execute(plan(built, "relay", "--no-build", "--port", "0"), built), 0);
  assert.deepEqual(built.runs[0].args, [...expected.slice(1, 3), "49152"]);
});

test("Night Shift web uses the site server with the port first", () => {
  const host = fakeHost({tools: [...WEB, "emcmake.bat"], files: [STATION]});
  const p = plan(host, "night-shift", "--web");
  assert.deepEqual(p.steps[0].command.slice(1), ["game-web", "BUILD=out"]);
  assert.deepEqual(p.run.command.slice(1), ["C:\\rs\\website\\serve.mjs", "8080", "C:\\rs\\out\\game-web\\player"]);
});

test("particles is web only and the default even on Windows", () => {
  const host = fakeHost({tools: [...WEB, "emcmake.bat"]});
  const p = plan(host, "particles");
  assert.equal(p.mode, "web");
  assert.deepEqual(p.steps[0].command.slice(1), ["particle-lab-web", "BUILD=out"]);
  throwsDev(() => plan(host, "particles", "--native"), /no native player[^]*lab-test/, 1);
});

test("web builds require Emscripten and fall back to an existing player", () => {
  throwsDev(() => plan(fakeHost({tools: WEB}), "fire", "--web"), /missing Emscripten[^]*set EMSDK/);
  const p = plan(fakeHost({tools: WEB, files: ["out/coal-web/player/index.html"]}), "fire", "--web");
  assert.equal(p.steps[0].status, "reuse");
});

test("other platforms default to the web player and reject --native", () => {
  const host = fakeHost({platform: "linux", tools: [...WEB, "emcmake"]});
  const p = plan(host, "fire");
  assert.equal(p.mode, "web");
  assert.match(p.notes[0], /Native players need Windows/);
  assert.deepEqual(p.run.command.slice(1), ["/rs/website/serve.mjs", "8080", "/rs/out/coal-web/player"]);
  throwsDev(() => plan(host, "fire", "--native"), /Windows only/);
});

// ---------- Windows process handling ----------

test("PATH lookup honours PATHEXT, quoted entries and case-insensitive names", () => {
  const host = fakeHost({files: ["C:\\Program Files\\GNU\\make.CMD", "C:\\emsdk\\emcmake.bat", "C:\\x\\tool.js"]});
  host.env = {Path: "\"C:\\Program Files\\GNU\";C:\\emsdk;C:\\x", PathExt: ".COM;.EXE;.BAT;.CMD;.JS"};
  assert.equal(envGet(host, "PATH"), host.env.Path);
  assert.equal(findExecutable("make", host), "C:\\Program Files\\GNU\\make.cmd");
  assert.equal(findExecutable("emcmake", host), "C:\\emsdk\\emcmake.bat");
  assert.equal(findExecutable("tool", host), null);
});

test("batch files run through cmd.exe with quoted arguments and unsafe input is refused", () => {
  const host = fakeHost({env: {ComSpec: "C:\\Windows\\System32\\cmd.exe"}});
  const spec = commandSpec(["C:\\Program Files\\GNU\\make.cmd", "coal", "BUILD=out"], host);
  assert.equal(spec.file, "C:\\Windows\\System32\\cmd.exe");
  assert.deepEqual(spec.args, ["/d", "/s", "/v:off", "/c", "\"\"C:\\Program Files\\GNU\\make.cmd\" \"coal\" \"BUILD=out\"\""]);
  assert.equal(spec.verbatim, true);
  for (const bad of ["a%PATH%", "a\"b", "line\nbreak", "dir\\"])
    throwsDev(() => commandSpec(["C:\\m\\make.bat", bad], host), /Refusing to pass/);
  const exe = commandSpec(["C:\\m\\make.exe", "a&b"], host);
  assert.deepEqual(exe, {file: "C:\\m\\make.exe", args: ["a&b"], cwd: "C:\\rs", verbatim: false});
});

test("commands display relative paths and quote spaces per platform", () => {
  const host = fakeHost();
  assert.equal(formatCommand(["C:\\tools\\make.exe", "coal", "BUILD=out"], host), "make coal BUILD=out");
  assert.equal(formatCommand(["C:\\rs\\out\\a b\\p.exe", "x y"], host), "\"out\\a b\\p.exe\" \"x y\"");
  const posix = fakeHost({platform: "linux"});
  assert.equal(formatCommand(["/usr/bin/node", "/rs/website/serve.mjs", "it's"], posix), "node website/serve.mjs 'it'\\''s'");
});

test("exit descriptions keep Windows crash codes readable", () => {
  assert.equal(describeExit({code: 3221225477}), "code 0xC0000005");
  assert.equal(describeExit({code: 2}), "code 2");
  assert.equal(describeExit({code: null, signal: "SIGKILL"}), "signal SIGKILL");
});

// ---------- execution with a fake process runner ----------

test("execute builds, checks the artifact and launches the player in order", async () => {
  const files = new Set();
  const host = fakeHost({tools: NATIVE, env: devShell});
  const isFile = host.isFile;
  host.isFile = f => files.has(f.toLowerCase()) || isFile(f);
  host.run = async spec => {
    host.runs.push(spec);
    if (spec.args[0] === "coal") files.add("c:\\rs\\out\\coal-native\\player\\last-coal.exe");
    return {code: 0, signal: null, interrupted: false};
  };
  const p = plan(host, "fire");
  assert.equal(await execute(p, host), 0);
  assert.deepEqual(host.runs.map(r => r.file), ["C:\\tools\\make.exe", "C:\\rs\\out\\coal-native\\player\\last-coal.exe"]);
  assert.equal(host.runs[1].cwd, "C:\\rs");
});

test("a failed build suggests --no-build when an older player exists", async () => {
  const host = fakeHost({tools: NATIVE, env: devShell, files: ["out/coal-native/player/last-coal.exe"], run: async () => ({code: 2, signal: null, interrupted: false})});
  await assert.rejects(execute(plan(host, "fire"), host), error => {
    assert.match(error.message, /make coal failed with code 2/);
    assert.match(error.hint[0], /\.\/dev\.cmd fire --no-build/);
    return true;
  });
});

test("a failed first export adds Blender recovery steps", async () => {
  const host = fakeHost({tools: [...NATIVE, "blender"], env: devShell, run: async () => ({code: 2, signal: null, interrupted: false})});
  await assert.rejects(execute(plan(host, "relay"), host), error => {
    assert.match(error.message, /make relay failed with code 2/);
    assert.match(error.hint.join("\n"), /Blender creates[^]*set BLENDER[^]*pnpm install --frozen-lockfile/);
    return true;
  });
});

test("a build that leaves no executable is reported", async () => {
  const host = fakeHost({tools: NATIVE, env: devShell});
  await assert.rejects(execute(plan(host, "viewer"), host), /finished but out\\viewer\\player\\model-viewer\.exe is missing/);
});

test("a player crash returns 1 and prints the code", async () => {
  const host = fakeHost({files: ["out/coal-native/player/last-coal.exe"], run: async () => ({code: 3221225477, signal: null, interrupted: false})});
  assert.equal(await execute(plan(host, "fire", "--no-build"), host), 1);
  assert.match(host.errors.at(-1), /last-coal\.exe exited with code 0xC0000005/);
});

test("a busy port fails before the server starts and a free port is resolved", async () => {
  const busy = fakeHost({files: ["out/coal-web/player/index.html"], reservePort: async () => { throw Object.assign(new Error("busy"), {code: "EADDRINUSE"}); }});
  await assert.rejects(execute(plan(busy, "fire", "--web", "--no-build"), busy), /Port 8080 is already in use[^]*/);
  assert.equal(busy.runs.length, 0);
  const free = fakeHost({files: ["out/coal-web/player/index.html"]});
  assert.equal(await execute(plan(free, "fire", "--web", "--no-build", "--port", "0"), free), 0);
  assert.deepEqual(free.runs[0].args.slice(1), ["49152", "C:\\rs\\out\\coal-web\\player"]);
  assert.ok(free.output.some(line => line.includes("http://127.0.0.1:49152/?hearth&scatter&refraction&water&shore")));
});

test("stopping the server with Ctrl+C is a clean exit", async () => {
  const host = fakeHost({files: ["out/particle-lab/player/index.html"], run: async () => ({code: null, signal: "SIGINT", interrupted: true})});
  assert.equal(await execute(plan(host, "particles", "--no-build"), host), 0);
  assert.ok(host.output.includes("Server stopped."));
});

test("a spawn failure becomes an observable error", async () => {
  const host = fakeHost({files: ["out/coal-native/player/last-coal.exe"], run: async () => { throw Object.assign(new Error("nope"), {code: "ENOENT"}); }});
  await assert.rejects(execute(plan(host, "fire", "--no-build"), host), /Could not start[^]*ENOENT/);
});

// ---------- main entry ----------

test("--json prints a parseable plan and never runs anything", async () => {
  const host = fakeHost({tools: NATIVE, env: devShell});
  host.run = async () => assert.fail("dry runs must not start processes");
  host.reservePort = async () => assert.fail("dry runs must not bind ports");
  assert.equal(await main(["fire", "--json"], host), 0);
  const parsed = JSON.parse(host.output.join("\n"));
  assert.equal(parsed.ok, true);
  assert.equal(parsed.target, "fire");
  assert.equal(parsed.steps[0].status, "build");
});

test("--dry-run prints the plan in words", async () => {
  const host = fakeHost({files: ["out/coal-native/player/last-coal.exe"]});
  host.run = async () => assert.fail("dry runs must not start processes");
  assert.equal(await main(["fire", "--dry-run"], host), 0);
  const text = host.output.join("\n");
  assert.match(text, /fire The Last Coal \(native\)/);
  assert.match(text, /Toolchain unavailable/);
  assert.match(text, /run +out\\coal-native\\player\\last-coal\.exe --hearth --scatter --refraction --water --shore/);
});

// A host with no tools, packs or players that fails the test if anything starts.
function bareHost(options = {}) {
  const host = fakeHost(options);
  host.run = async () => assert.fail("previews must not start processes");
  host.reservePort = async () => assert.fail("previews must not bind ports");
  return host;
}

test("--dry-run shows the commands and the missing tools without any toolchain", async () => {
  const host = bareHost();
  assert.equal(await main(["game", "--dry-run", "--", "--fps", "--size", "1600x900"], host), 0);
  const text = host.output.join("\n");
  assert.match(text, /game Night Shift \(native\)/);
  assert.match(text, /Preview only/);
  for (const label of ["GNU Make", "CMake", "Ninja", "MSVC x64 compiler", "Slang compiler", "Blender"])
    assert.match(text, new RegExp(`needs  ${label}`));
  assert.match(text, /build {2}make game BUILD=out/);
  assert.match(text, /run +out\\game\\player\\night-shift\.exe --fps --size 1600x900/);
  assert.deepEqual(host.errors, []);
});

test("--json lists missing tools beside the exact commands", async () => {
  const host = bareHost();
  assert.equal(await main(["game", "--json", "--", "--fps"], host), 0);
  const parsed = JSON.parse(host.output.join("\n"));
  assert.equal(parsed.ok, true);
  assert.equal(parsed.ready, false);
  assert.deepEqual(parsed.missing.map(m => m.tool), ["make", "cmake", "ninja", "msvc", "slangc", "blender"]);
  assert.ok(parsed.missing.every(m => m.label && m.hint.length));
  assert.equal(parsed.steps[0].status, "blocked");
  assert.deepEqual(parsed.steps[0].command, ["make", "game", "BUILD=out"]);
  assert.deepEqual(parsed.run.command, ["C:\\rs\\out\\game\\player\\night-shift.exe", "--fps"]);
});

test("web previews work on every platform without tools", async () => {
  for (const platform of ["win32", "linux", "darwin"])
    for (const [name, make, url] of [
      ["fire", "coal-web", "http://127.0.0.1:8081/?hearth&scatter&refraction&water&shore"],
      ["relay", "relay-web", "http://127.0.0.1:8081/"],
    ]) {
      const host = bareHost({platform});
      assert.equal(await main([name, "--web", "--port", "8081", "--json"], host), 0);
      const parsed = JSON.parse(host.output.join("\n"));
      assert.equal(parsed.ready, false);
      assert.ok(parsed.missing.some(m => m.tool === "emcmake"));
      assert.deepEqual(parsed.steps[0].command, ["make", make, "BUILD=out"]);
      assert.equal(parsed.run.url, url);
    }
});

test("a Night Line preview keeps the pack command when Blender is missing", () => {
  const p = plan(fakeHost({tools: NATIVE, env: devShell}), "night-line", "--dry-run");
  assert.equal(p.ready, false);
  assert.deepEqual(p.steps.map(s => s.status), ["build", "blocked"]);
  assert.deepEqual(p.steps[1].command.slice(-2), ["--out", "out/night-line"]);
  assert.deepEqual(p.missing.map(m => m.tool), ["blender"]);
});

test("plans that can launch are marked ready", () => {
  assert.equal(plan(fakeHost({tools: NATIVE, env: devShell}), "fire", "--dry-run").ready, true);
  const reused = plan(fakeHost({files: ["out/coal-native/player/last-coal.exe"]}), "fire", "--dry-run");
  assert.equal(reused.ready, true);
  assert.equal(reused.steps[0].status, "reuse");
});

test("real launches and impossible previews still fail", async () => {
  for (const [argv, code, pattern] of [
    [["game"], 1, /toolchain is incomplete/],
    [["game", "--web"], 1, /toolchain is incomplete/],
    [["game", "--no-build", "--dry-run"], 1, /No existing build/],
    [["particles", "--native", "--dry-run"], 1, /no native player/],
    [["gmae", "--dry-run"], 2, /Unknown command gmae/],
    [["game", "--dry-run", "--port", "x"], 2, /Invalid port/],
    [["game", "--dry-run", "--bad"], 2, /Unknown option --bad/],
    [["game", "--web", "--dry-run", "--", "1024"], 2, /Cannot pass/],
  ]) {
    const host = bareHost();
    assert.equal(await main(argv, host), code, argv.join(" "));
    assert.match(host.errors.join("\n"), pattern);
  }
  const linux = bareHost({platform: "linux"});
  assert.equal(await main(["game", "--native", "--dry-run"], linux), 1);
  assert.match(linux.errors.join("\n"), /Windows only/);
  const blocked = bareHost();
  await assert.rejects(execute(plan(blocked, "game", "--dry-run"), blocked), /Cannot launch game with missing tools/);
});

test("errors are printed with hints and JSON errors stay parseable", async () => {
  const host = fakeHost();
  assert.equal(await main(["fier"], host), 2);
  assert.match(host.errors.join("\n"), /Unknown command fier[^]*Did you mean fire/);
  const json = fakeHost();
  assert.equal(await main(["fire", "--json", "--no-build"], json), 1);
  const parsed = JSON.parse(json.output.join("\n"));
  assert.equal(parsed.ok, false);
  assert.match(parsed.error, /No existing build/);
});

test("old Node versions are refused", async () => {
  const host = fakeHost();
  host.nodeVersion = "22.12.0";
  assert.equal(await main(["list"], host), 1);
  assert.match(host.errors[0], /Node\.js 24 or newer is required, found 22\.12\.0/);
});

test("help, player help, list and doctor describe every player", async () => {
  const help = fakeHost();
  assert.equal(await main([], help), 0);
  for (const name of Object.keys(TARGETS)) assert.match(help.output[0], new RegExp(`\\n  ${name}\\s`));
  const fire = fakeHost();
  assert.equal(await main(["fire", "--help"], fire), 0);
  assert.match(fire.output[0], /make coal, then out\/coal-native\/player\/last-coal\.exe --hearth/);
  assert.match(fire.output[0], /make help says Build the Windows fire example/);
  const shift = fakeHost();
  assert.equal(await main(["help", "night-shift"], shift), 0);
  assert.match(shift.output[0], /Night Shift[^]*Night Line pack with Blender once[^]*examples\/game\/README\.md/);
  const relay = fakeHost();
  assert.equal(await main(["relay", "--help"], relay), 0);
  assert.match(relay.output[0], /Relay rigs with Blender once[^]*examples\/relay\/README\.md/);
  const list = fakeHost({files: ["out/coal-native/player/last-coal.exe"], makefile: OLD_MAKEFILE});
  assert.equal(await main(["list", "--json"], list), 0);
  const rows = JSON.parse(list.output[0]).players;
  const fireNative = rows.find(r => r.name === "fire").modes.find(m => m.mode === "native");
  assert.equal(fireNative.built, true);
  assert.equal(rows.find(r => r.name === "game").modes[0].makeTarget, false);
  const doctor = fakeHost({tools: NATIVE, env: devShell});
  doctor.run = async () => assert.fail("doctor must not start processes");
  assert.equal(await main(["doctor"], doctor), 0);
  assert.match(doctor.output[0], /MSVC x64 compiler\s+ok/);
  assert.match(doctor.output[0], /fire\s+native\s+can build/);
  assert.match(doctor.output[0], /fire\s+web\s+blocked/);
});

// ---------- repository contracts ----------

test("the real Makefile provides the targets dev relies on today", () => {
  const targets = readMakeTargets(MAKEFILE);
  for (const target of Object.values(TARGETS))
    for (const mode of ["native", "web"]) if (target[mode]) assert.ok(targets.has(target[mode].make), target[mode].make);
  assert.match(targets.get("coal"), /fire example/);
  assert.equal(targets.has("generator"), false);
  assert.equal(readMakeTargets("viewer-capture: OUTPUT ?= x\nviewer-capture: ## Save a PNG\n").get("viewer-capture"), "Save a PNG");
});

test("launchers delegate to tools/dev.mjs with portable line endings", () => {
  const sh = readFileSync(path.join(repo, "dev"), "utf8");
  assert.ok(sh.startsWith("#!/bin/sh\n"));
  assert.ok(!sh.includes("\r"), "./dev must use LF line endings");
  assert.match(sh, /exec "\$node_bin" "\$here\/tools\/dev\.mjs" "\$@"/);
  const cmd = readFileSync(path.join(repo, "dev.cmd"), "utf8");
  assert.match(cmd, /"%~dp0tools\\dev\.mjs" %\*/);
  assert.match(cmd, /exit \/b %ERRORLEVEL%/);
});

test("server scripts and example paths named by dev exist", () => {
  const guides = Object.values(TARGETS).map(t => t.guide);
  for (const file of [...guides, "website/serve.mjs", "examples/model-viewer/serve.mjs", "examples/relay/serve.mjs", "examples/relay/build.mjs", "examples/night-line/build.mjs", "examples/night-line/night-line.stage"])
    assert.ok(readFileSync(path.join(repo, file)).length > 0, file);
  assert.equal(buildUrl(8080, []), "http://127.0.0.1:8080/");
});
