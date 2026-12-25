// RaySynapse developer launcher behind ./dev, dev.cmd and make start. See docs/dev.md.
// Builds a player with the documented make target, then launches the native
// executable or serves the WebGPU folder on 127.0.0.1. Nothing runs through a
// shell. Batch shims go through cmd.exe only with quoted, validated arguments.
import {execFileSync, spawn} from "node:child_process";
import {accessSync, constants, readdirSync, readFileSync, realpathSync, statSync} from "node:fs";
import {createServer} from "node:net";
import path from "node:path";
import {fileURLToPath} from "node:url";
import {ToolError, activate, fetchSlang, which} from "./toolchain.mjs";

export const MIN_NODE = 24;
export const LOOPBACK = "127.0.0.1";
export const DEFAULT_PORT = 8080;
export const BUILD_DIR = "out";

export class DevError extends Error {
  constructor(message, {hint = [], code = 1} = {}) {
    super(message);
    this.name = "DevError";
    this.hint = [hint].flat().filter(Boolean);
    this.code = code;
  }
}
const usageError = (message, hint) => new DevError(message, {hint, code: 2});

const FIRE_PRESET = ["hearth", "scatter", "refraction", "water", "shore"];
const VIEWER_EXE = "out/viewer/player/model-viewer.exe";
const VIEWER_WEB = "out/viewer-web/player";

// Files that a build script exports with Blender once and reuses afterwards.
// The scripts own stale, partial and edited output. dev only checks whether
// the files exist so a first run without Blender fails before a long build.
const STATION = {label: "Night Line pack", script: "examples/night-line/build.mjs", files: ["out/night-line/night-line.pack"]};
const INSTRUMENTS = {label: "Relay rigs", script: "examples/relay/build.mjs", files: ["out/relay-models/relay.rig", "out/relay-models/spare.rig"]};

// Each player names the make target that builds it and the file that proves
// the build exists. Preset arguments are dropped by --plain. Fixed arguments
// select the scene and always apply. The menu offers each choice. Prepared files belong to the make target,
// or to the separate pack step when the player has one.
export const TARGETS = Object.freeze({
  fire: {
    title: "The Last Coal",
    summary: "Wood fire with the hearth burn, smoke scattering, heat refraction and the shore water view",
    aliases: ["coal", "last-coal"],
    guide: "examples/last-coal/README.md",
    native: {make: "coal", exe: "out/coal-native/player/last-coal.exe", preset: FIRE_PRESET.map(f => "--" + f), tools: ["ctest"]},
    web: {make: "coal-web", player: "out/coal-web/player", server: "site", preset: FIRE_PRESET},
  },
  viewer: {
    title: "Model viewer",
    summary: "Procedural rangefinder with orbit, light sweep and quality presets",
    aliases: ["model-viewer"],
    guide: "examples/model-viewer/README.md",
    native: {make: "viewer", exe: VIEWER_EXE},
    web: {make: "viewer-web", player: VIEWER_WEB, server: "viewer"},
  },
  cosmos: {
    title: "Pocket Cosmos",
    summary: "Ringed planet assembled from C++ shapes in the model viewer",
    aliases: ["orrery", "pocket-cosmos"],
    guide: "docs/drawing.md",
    native: {make: "viewer", exe: VIEWER_EXE, args: ["--orrery"]},
    web: {make: "viewer-web", player: VIEWER_WEB, server: "viewer", query: ["orrery"]},
  },
  "night-line": {
    title: "Night Line",
    summary: "Blender railway hall staged in the model viewer with Studio",
    aliases: ["nightline"],
    guide: "examples/night-line/README.md",
    native: {
      make: "viewer", exe: VIEWER_EXE,
      args: ["out/night-line/night-line.pack", "--stage", "examples/night-line/night-line.stage", "--studio"],
      pack: {prepared: STATION, out: "out/night-line", needs: STATION.files},
    },
    web: {
      make: "viewer-web", player: VIEWER_WEB, server: "viewer", query: ["stage"],
      pack: {prepared: STATION, out: "out/night-line", player: VIEWER_WEB, needs: [VIEWER_WEB + "/demo.pack", VIEWER_WEB + "/demo.stage"]},
    },
  },
  particles: {
    title: "Particle Lab",
    summary: "Browser particle graph editor",
    aliases: ["particle-lab", "lab"],
    guide: "examples/particle-lab/README.md",
    web: {make: "particle-lab-web", player: "out/particle-lab/player", server: "site"},
    nativeHint: "Particle Lab runs in the browser. Run make lab-test for the CPU replay without a window.",
  },
  game: {
    title: "Night Shift",
    summary: "Short first-person game at the Night Line ticket counter",
    aliases: ["night-shift", "nightshift"],
    guide: "examples/game/README.md",
    choices: {renderer: {Pipeline: ["--pipeline"], Forward: []}},
    native: {make: "game", exe: "out/game/player/night-shift.exe", prepared: STATION},
    web: {make: "game-web", player: "out/game-web/player", server: "site", prepared: STATION},
  },
  crossing: {
    title: "Signal Crossing",
    summary: "Steer a courier through matching rings with a live camera and GPU animation",
    aliases: ["signal-crossing"],
    guide: "examples/stage-check/README.md",
    native: {make: "crossing", exe: "out/stage-check/player/stage-check.exe", args: ["--crossing"]},
    web: {make: "crossing-web", player: "out/stage-web/player", server: "site", query: ["crossing"]},
  },
  orbit: {
    title: "Tidal Relay",
    summary: "Top-down arcade game with live mesh and material updates",
    aliases: ["tidal-relay", "tidal"],
    guide: "examples/orbit/README.md",
    native: {make: "orbit", exe: "out/orbit/player/orbit.exe", tools: ["ctest"]},
    web: {make: "orbit-web", player: "out/orbit-web/player", server: "site"},
  },
  district: {
    title: "District",
    summary: "City blocks that load around you, a crowd posed on the GPU, a live screen and a quality switch",
    aliases: ["city"],
    guide: "examples/district/README.md",
    native: {make: "district", exe: "out/district/player/district.exe"},
    web: {make: "district-web", player: "out/district-web/player", server: "site"},
  },
  "sound-walk": {
    title: "Sound Walk",
    summary: "A yard to listen to: a fire, a hall that echoes, a drone that flies by and music that follows you",
    aliases: ["sound"],
    guide: "examples/sound-walk/README.md",
    native: {make: "sound-walk", exe: "out/sound-walk/player/sound-walk.exe"},
    web: {make: "sound-walk-web", player: "out/sound-walk-web/player", server: "site"},
  },
  "physics-yard": {
    title: "Physics Yard",
    summary: "A crash test dummy climbs, swims, drives through a wall, falls over and winds time back",
    aliases: ["physics"],
    guide: "examples/physics-yard/README.md",
    native: {make: "physics-yard", exe: "out/physics-yard/player/physics-yard.exe"},
    web: {make: "physics-yard-web", player: "out/physics-yard-web/player", server: "site"},
  },
  "toy-town": {
    title: "Toy Town",
    summary: "Two hundred wooden people run errands and find another way when you put a crate in front of them",
    aliases: ["town", "navigation", "pathfinding"],
    guide: "examples/toy-town/README.md",
    native: {make: "toy-town", exe: "out/toy-town/player/toy-town.exe"},
    web: {make: "toy-town-web", player: "out/toy-town-web/player", server: "site"},
  },
  hills: {
    title: "Hills",
    summary: "The robot walks over generated hills with a painted path, ground layers and tracks it leaves",
    aliases: ["terrain"],
    guide: "examples/hills/README.md",
    native: {make: "hills", exe: "out/hills/player/hills.exe"},
    web: {make: "hills-web", player: "out/hills-web/player", server: "site"},
  },
  fires: {
    title: "Fires",
    summary: "Burning logs, five barrels and tyre smoke on the stock pipeline, with wind, lamps and a second quality",
    aliases: ["volumes", "smoke"],
    guide: "examples/fires/README.md",
    native: {make: "fires", exe: "out/fires/player/fires.exe"},
    web: {make: "fires-web", player: "out/fires-web/player", server: "site"},
  },
  relay: {
    title: "Relay",
    summary: "Brass telegraph keys modelled and animated in Blender, with blended calls and live replacement",
    aliases: [],
    guide: "examples/relay/README.md",
    native: {make: "relay", exe: "out/relay/player/relay.exe", prepared: INSTRUMENTS, tools: ["ctest"], noArguments: true},
    web: {make: "relay-web", player: "out/relay-web/player", server: "relay", prepared: INSTRUMENTS},
  },
  typescript: {
    title: "TypeScript",
    summary: "The robot in a small game written in TypeScript with the npm package of this checkout",
    aliases: ["ts", "npm"],
    guide: "examples/typescript/README.md",
    web: {make: "typescript-web", player: "out/typescript/player", server: "site"},
    nativeHint: "The TypeScript package draws in browsers. For Windows start from the C++ starter with ./dev new.",
  },
});

const COMMANDS = ["start", "new", "list", "doctor", "help"];
const SERVERS = {viewer: "examples/model-viewer/serve.mjs", relay: "examples/relay/serve.mjs", site: "website/serve.mjs"};

const TOOLS = {
  make: {label: "GNU Make", names: ["make", "mingw32-make", "gmake"], hint: "Install GNU Make 4 or newer and put make on PATH."},
  cmake: {label: "CMake", names: ["cmake"], hint: "Install CMake 3.28 or newer and put it on PATH."},
  ctest: {label: "CTest", names: ["ctest"], hint: "CTest ships with CMake. Reinstall CMake or fix PATH."},
  ninja: {label: "Ninja", names: ["ninja"], hint: "Install Ninja and put it on PATH, or set GENERATOR to another CMake generator."},
  slangc: {label: "Slang compiler", names: ["slangc"], hint: "Put slangc from Slang 2026.24 on PATH."},
  emcmake: {label: "Emscripten", names: ["emcmake"], hint: "Install Emscripten 7.0.5 from https://github.com/emscripten-core/emsdk beside this checkout, or set EMSDK to its folder."},
  msvc: {label: "MSVC x64 compiler"},
  blender: {label: "Blender", names: ["blender"], hint: "Install Blender 5.1, then set BLENDER to its executable or put blender on PATH.", optional: true},
};

// ---------- environment and paths ----------

export function envGet(host, name) {
  const env = host.env ?? {};
  if (Object.hasOwn(env, name)) return env[name];
  if (host.platform !== "win32") return undefined;
  const lower = name.toLowerCase();
  for (const key of Object.keys(env)) if (key.toLowerCase() === lower) return env[key];
  return undefined;
}

const abs = (host, rel) => host.path.join(host.root, ...rel.split("/"));

export function relDisplay(host, file) {
  const p = host.path;
  if (typeof file !== "string" || !p.isAbsolute(file)) return file;
  const r = p.relative(host.root, file);
  return r && !r.startsWith("..") && !p.isAbsolute(r) ? r : file;
}

function launcher(host) {
  const value = envGet(host, "RAYSYNAPSE_DEV");
  if (value && /^[\w./\\:-]{1,64}$/.test(value)) return value;
  return host.platform === "win32" ? "./dev.cmd" : "./dev";
}

function stamp(date) {
  if (!(date instanceof Date) || Number.isNaN(date.getTime())) return "an unknown time";
  const two = n => String(n).padStart(2, "0");
  return `${date.getFullYear()}-${two(date.getMonth() + 1)}-${two(date.getDate())} ${two(date.getHours())}:${two(date.getMinutes())}`;
}

// Finds an executable on PATH. Windows honours PATHEXT but only for file types
// that can be started, and strips quotes that installers leave around entries.
export function findExecutable(name, host) {
  const p = host.path;
  const win = host.platform === "win32";
  const dirs = (envGet(host, "PATH") ?? "").split(win ? ";" : ":")
    .map(d => d.trim().replace(/^"(.*)"$/, "$1")).filter(Boolean);
  const runnable = [".com", ".exe", ".bat", ".cmd"];
  const exts = !win || p.extname(name) ? [""]
    : (envGet(host, "PATHEXT") || ".COM;.EXE;.BAT;.CMD").split(";").map(e => e.trim().toLowerCase()).filter(e => runnable.includes(e));
  for (const dir of dirs)
    for (const ext of exts) {
      const file = p.join(dir, name + ext);
      if (host.isExecutable(file)) return file;
    }
  return null;
}

// ---------- tool probe ----------

function probeMsvc(host) {
  if (host.platform !== "win32") return {ok: false, path: null, detail: "Windows only"};
  const cl = findExecutable("cl", host) ?? findExecutable("clang-cl", host);
  if (!cl) return {ok: false, path: null, detail: "cl.exe is not on PATH"};
  const arch = envGet(host, "VSCMD_ARG_TGT_ARCH");
  if (arch && arch.toLowerCase() !== "x64") return {ok: false, path: cl, detail: `the developer shell targets ${arch}`};
  if (!envGet(host, "INCLUDE")) return {ok: false, path: cl, detail: "INCLUDE is unset outside a developer shell"};
  return {ok: true, path: cl, detail: arch ? "x64 developer shell" : ""};
}

// Mirrors the Program Files search in examples/night-line/build.mjs.
function findBlenderInstall(host) {
  if (host.platform !== "win32" || !host.readdir) return null;
  for (const programs of [envGet(host, "ProgramFiles"), envGet(host, "ProgramFiles(x86)")].filter(Boolean)) {
    const base = host.path.join(programs, "Blender Foundation");
    let versions = [];
    try {
      versions = host.readdir(base);
    } catch {
      continue;
    }
    for (const version of versions.sort((a, b) => b.localeCompare(a, undefined, {numeric: true}))) {
      const exe = host.path.join(base, version, "blender.exe");
      if (host.isFile(exe)) return exe;
    }
  }
  return null;
}

export function probeTools(host) {
  const result = {};
  for (const [name, info] of Object.entries(TOOLS)) {
    if (name === "msvc") {
      result.msvc = {name, label: info.label, optional: host.platform !== "win32", ...probeMsvc(host)};
      continue;
    }
    let found = null;
    if (name === "blender") found = envGet(host, "BLENDER")?.trim() || findBlenderInstall(host);
    for (const candidate of info.names) found ??= findExecutable(candidate, host);
    result[name] = {name, label: info.label, ok: Boolean(found), path: found, detail: "", optional: Boolean(info.optional)};
  }
  return result;
}

function generatorUsesNinja(host) {
  const generator = envGet(host, "GENERATOR");
  return generator === undefined || generator === "Ninja";
}

export function requiredTools(mode, spec, host) {
  if (mode === "web") return ["make", "cmake", "ninja", "emcmake", "slangc"];
  return ["make", "cmake", ...(generatorUsesNinja(host) ? ["ninja"] : []), "msvc", "slangc", ...(spec.tools ?? [])];
}

function msvcHint(host) {
  const vs = host.findVisualStudio?.();
  if (!vs) return ["Install Visual Studio 2022 with Desktop development with C++, then open the x64 Native Tools Command Prompt."];
  const p = host.path;
  return [
    `In PowerShell run & "${p.join(vs, "Common7", "Tools", "Launch-VsDevShell.ps1")}" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation`,
    `In cmd run "${p.join(vs, "VC", "Auxiliary", "Build", "vcvars64.bat")}"`,
  ];
}

const describeTool = tool => tool.detail && !tool.ok ? `${tool.label} (${tool.detail})` : tool.label;
const toolHints = (names, host) => names.flatMap(n => n === "msvc" ? msvcHint(host) : [TOOLS[n].hint]);

// ---------- Makefile ----------

export function readMakeTargets(text) {
  const targets = new Map();
  for (const line of text.split(/\r?\n/)) {
    const match = /^([\w-]+):(?!=)(.*)$/.exec(line);
    if (!match) continue;
    const description = /##\s*(.+)$/.exec(match[2])?.[1].trim();
    if (description || !targets.has(match[1])) targets.set(match[1], description ?? targets.get(match[1]) ?? "");
  }
  return targets;
}

export function loadMakeTargets(host) {
  const file = host.path.join(host.root, "Makefile");
  try {
    return readMakeTargets(host.readText(file));
  } catch (error) {
    throw new DevError(`Cannot read ${file} (${error.code ?? error.message}).`, {hint: "Run dev from a complete RaySynapse checkout."});
  }
}

// ---------- command line ----------

function distance(a, b) {
  const row = Array.from({length: b.length + 1}, (_, i) => i);
  for (let i = 1; i <= a.length; i++) {
    let previous = row[0];
    row[0] = i;
    for (let j = 1; j <= b.length; j++) {
      const saved = row[j];
      row[j] = Math.min(row[j] + 1, row[j - 1] + 1, previous + (a[i - 1] === b[j - 1] ? 0 : 1));
      previous = saved;
    }
  }
  return row[b.length];
}

function suggest(word, choices) {
  let best = null, score = 3;
  for (const choice of choices) {
    const d = distance(word.toLowerCase(), choice);
    if (d < score) [best, score] = [choice, d];
  }
  return best;
}

export function resolveTarget(name) {
  const lower = name.toLowerCase();
  for (const [key, target] of Object.entries(TARGETS))
    if (key === lower || target.aliases.includes(lower)) return key;
  const choice = suggest(lower, [...Object.keys(TARGETS), ...COMMANDS]);
  throw usageError(`Unknown command ${name}.`, [choice ? `Did you mean ${choice}?` : "", "Run dev list to see every player."]);
}

export function parsePort(value) {
  if (typeof value === "string" && /^\d{1,5}$/.test(value)) {
    const port = Number(value);
    if (port <= 65535) return port;
  }
  throw usageError(`Invalid port ${JSON.stringify(String(value))}.`, "Use a whole number from 1 to 65535, or 0 for a free port.");
}

const FLAGS = ["--web", "--native", "--port", "--no-build", "--dry-run", "--json", "--plain", "--help"];

export function parseCommandLine(argv) {
  const split = argv.indexOf("--");
  const head = split < 0 ? argv : argv.slice(0, split);
  const request = {
    command: null, target: null, web: false, native: false, port: undefined,
    noBuild: false, dryRun: false, json: false, plain: false, help: false,
    extra: split < 0 ? [] : argv.slice(split + 1), given: [],
  };
  const positionals = [];
  for (let i = 0; i < head.length; i++) {
    const arg = head[i];
    if (!arg.startsWith("-") || arg === "-") {
      positionals.push(arg);
      continue;
    }
    const eq = arg.startsWith("--") ? arg.indexOf("=") : -1;
    const flag = eq < 0 ? arg : arg.slice(0, eq);
    const inline = eq < 0 ? undefined : arg.slice(eq + 1);
    if (inline !== undefined && flag !== "--port") throw usageError(`${flag} does not take a value.`);
    switch (flag) {
      case "--web": request.web = true; break;
      case "--native": request.native = true; break;
      case "--no-build": request.noBuild = true; break;
      case "--dry-run": request.dryRun = true; break;
      case "--json": request.json = true; break;
      case "--plain": request.plain = true; break;
      case "-h": case "--help": request.help = true; break;
      case "--port": {
        const value = inline ?? head[++i];
        if (value === undefined) throw usageError("--port needs a number.", "For example --port 8081, or --port 0 for a free port.");
        request.port = parsePort(value);
        break;
      }
      default: {
        const choice = suggest(flag, FLAGS);
        throw usageError(`Unknown option ${flag}.`, [
          choice ? `Did you mean ${choice}?` : "",
          "Pass player options after --, for example dev fire -- --wind 0.8",
        ]);
      }
    }
    if (flag !== "-h") request.given.push(flag);
  }

  const [first, ...rest] = positionals;
  const word = first?.toLowerCase();
  if (first === undefined) {
    request.command = "help";
    request.bare = !request.help && !request.given.length;
  }
  else if (word === "new") {
    request.command = "new";
    request.folder = rest.shift();
    if (!request.folder && !request.help) throw usageError("Name a folder for the project.", "For example dev new ../my-game");
  }
  else if (word === "help") {
    request.command = "help";
    if (rest.length) request.target = resolveTarget(rest.shift());
  } else if (["start", "list", "doctor"].includes(word)) request.command = word;
  else {
    request.command = "run";
    request.target = resolveTarget(first);
  }
  if (rest.length) throw usageError(`Unexpected argument ${rest[0]}.`, "Put player arguments after --, for example dev fire -- --wind 0.8");

  if (request.help) {
    // Help wins over every other flag so dev fire --web --help still explains fire.
    request.command = "help";
    return request;
  }
  if (request.json) request.dryRun = true;
  if (request.command !== "run") {
    const allowed = ["help", "start"].includes(request.command) ? [] : ["--json"];
    const stray = request.given.find(f => !allowed.includes(f));
    if (stray) throw usageError(`${stray} only applies to player commands such as dev fire.`);
    if (request.extra.length) throw usageError("Arguments after -- need a player command such as dev fire.");
    return request;
  }
  if (request.web && request.native) throw usageError("Choose either --web or --native.");
  if (request.native && request.port !== undefined) throw usageError("--port only applies to --web.");
  return request;
}

// ---------- planning ----------

export function chooseMode(request, host) {
  const target = TARGETS[request.target];
  const want = request.native ? "native" : request.web || request.port !== undefined ? "web" : null;
  if (want === "native") {
    if (!target.native) throw new DevError(`${target.title} has no native player.`, {hint: target.nativeHint ?? "Use --web."});
    if (host.platform !== "win32") throw new DevError("Native players use Direct3D 12 and run on Windows only.", {hint: "Use --web for the WebGPU player."});
    return {mode: "native", note: null};
  }
  if (want === "web") return {mode: "web", note: null};
  if (target.native && host.platform === "win32") return {mode: "native", note: null};
  const note = target.native ? "Native players need Windows. Using the WebGPU player." : null;
  return {mode: "web", note};
}

export function queryFromExtras(extra) {
  return extra.map(token => {
    const match = /^(?:--)?([A-Za-z][\w-]*)(?:=([^]*))?$/.exec(token);
    if (!match) throw usageError(`Cannot pass ${JSON.stringify(token)} to a web player.`,
      "Web players take URL options after --, such as dense or particles=1024.");
    return match[2] === undefined ? match[1] : `${match[1]}=${encodeURIComponent(match[2])}`;
  });
}

export function buildUrl(port, query) {
  return `http://${LOOPBACK}:${port}/${query.length ? "?" + query.join("&") : ""}`;
}

export function serverCommand(server, player, port, host) {
  const script = abs(host, SERVERS[server]);
  // The site server takes the port first. The viewer and Relay take the folder first.
  return server === "site"
    ? [host.execPath, script, String(port), player]
    : [host.execPath, script, player, String(port)];
}

const EXPORT_RECOVERY = "If the export failed, set BLENDER to the Blender 5.1 executable and run pnpm install --frozen-lockfile once.";
const isPrepared = (prepared, host) => prepared.files.every(f => host.isFile(abs(host, f)));
const preparedPaths = (prepared, host) => prepared.files.map(f => relDisplay(host, abs(host, f))).join(" and ");
const firstExport = (prepared, host) => `Blender creates ${preparedPaths(prepared, host)} on the first run. Later runs reuse matching files.`;

const describeMissing = (name, host, ctx, extra = []) =>
  ({tool: name, label: TOOLS[name].label, detail: ctx.probe[name].detail, hint: [...toolHints([name], host), ...extra]});

// Missing tools stop a real launch. A preview records them in gaps and keeps
// the intended command in a blocked step that execute refuses to run.
function planMake(spec, mode, request, host, ctx, notes, gaps) {
  const artifact = abs(host, mode === "native" ? spec.exe : spec.player + "/index.html");
  const shown = relDisplay(host, artifact);
  const have = host.isFile(artifact);
  const built = () => stamp(host.mtime(artifact));
  const make = ctx.probe.make;
  const step = {
    kind: "make", label: `make ${spec.make}`, target: spec.make,
    command: make.ok ? [make.path, spec.make, `BUILD=${BUILD_DIR}`] : null,
    produces: [artifact], status: "build", reason: "incremental build",
  };
  const flags = mode === "web" ? " --web" : "";
  if (request.noBuild) {
    if (!have) throw new DevError(`No existing build at ${shown}.`, {hint: `Run ${launcher(host)} ${request.target}${flags} without --no-build to build it.`});
    return {...step, status: "reuse", reason: `--no-build, built ${built()}`};
  }
  if (!ctx.makeTargets.has(spec.make)) {
    if (have) {
      notes.push(`The Makefile has no ${spec.make} target. Using the existing build ${shown} from ${built()}.`);
      return {...step, status: "reuse", reason: "make target missing"};
    }
    throw new DevError(`The Makefile has no ${spec.make} target and ${shown} does not exist.`,
      {hint: ["Run make help to list the available targets.", "Update this checkout if the target was added recently."]});
  }
  const exporting = Boolean(spec.prepared) && !isPrepared(spec.prepared, host);
  const required = [...requiredTools(mode, spec, host), ...(exporting ? ["blender"] : [])];
  const missing = required.filter(name => !ctx.probe[name].ok);
  if (missing.length) {
    const names = missing.map(name => describeTool(ctx.probe[name])).join(", ");
    const hint = [...toolHints(missing, host), ...(missing.includes("blender") ? [firstExport(spec.prepared, host)] : [])];
    if (have) {
      notes.push(`Toolchain unavailable (missing ${names}). Using the existing build ${shown} from ${built()}. Source changes since then are not included.`);
      notes.push(...hint);
      return {...step, status: "reuse", reason: "toolchain unavailable"};
    }
    if (!request.dryRun) throw new DevError(`Cannot build ${shown} because the toolchain is incomplete (missing ${names}).`, {hint});
    for (const name of missing) gaps.push(describeMissing(name, host, ctx, name === "blender" ? [firstExport(spec.prepared, host)] : []));
    if (exporting && !missing.includes("blender")) notes.push(firstExport(spec.prepared, host));
    return {...step, command: step.command ?? ["make", spec.make, `BUILD=${BUILD_DIR}`], status: "blocked", reason: "missing tools"};
  }
  if (!exporting) return step;
  const note = firstExport(spec.prepared, host);
  notes.push(note);
  return {...step, recovery: [note, EXPORT_RECOVERY]};
}

function planPack(pack, request, host, ctx, notes, gaps) {
  const {prepared} = pack;
  const needs = pack.needs.map(f => abs(host, f));
  const absent = needs.find(f => !host.isFile(f));
  const command = [host.execPath, abs(host, prepared.script), "--out", pack.out, ...(pack.player ? ["--player", pack.player] : [])];
  const step = {kind: "node", label: prepared.label, command, produces: needs, status: "build", reason: "reuses a matching pack"};
  if (request.noBuild) {
    if (absent) throw new DevError(`No existing ${prepared.label} at ${relDisplay(host, absent)}.`, {hint: `Run ${launcher(host)} ${request.target}${pack.player ? " --web" : ""} without --no-build to create it.`});
    return {...step, status: "reuse", reason: "--no-build"};
  }
  if (isPrepared(prepared, host)) return step;
  const note = firstExport(prepared, host);
  if (!ctx.probe.blender.ok) {
    if (absent) {
      if (!request.dryRun) throw new DevError(`Cannot create the ${prepared.label} because Blender was not found.`, {hint: [...toolHints(["blender"], host), note]});
      gaps.push(describeMissing("blender", host, ctx, [note]));
      return {...step, status: "blocked", reason: "missing Blender"};
    }
    notes.push(`Blender was not found. Using the ${prepared.label} already installed in ${pack.player}.`);
    return {...step, status: "reuse", reason: "Blender unavailable"};
  }
  notes.push(note);
  return {...step, recovery: [note, EXPORT_RECOVERY]};
}

export function createContext(host) {
  let probe, makeTargets;
  return {
    get probe() { return probe ??= probeTools(host); },
    get makeTargets() { return makeTargets ??= loadMakeTargets(host); },
  };
}

export function planRun(request, host, ctx = createContext(host)) {
  const target = TARGETS[request.target];
  const {mode, note} = chooseMode(request, host);
  const spec = target[mode];
  if (spec.noArguments && request.extra.length)
    throw usageError(`The native ${target.title} player takes no arguments.`, `Remove ${request.extra.join(" ")} and use the keys listed in ${target.guide}.`);
  const notes = note ? [note] : [];
  const missing = [];
  const steps = [planMake(spec, mode, request, host, ctx, notes, missing)];
  if (spec.pack) steps.push(planPack(spec.pack, request, host, ctx, notes, missing));
  const ready = steps.every(step => step.status !== "blocked");

  let run;
  if (mode === "native") {
    const exe = abs(host, spec.exe);
    const args = [...(spec.args ?? []), ...(request.plain ? [] : spec.preset ?? []), ...request.extra];
    run = {kind: "native", command: [exe, ...args], cwd: host.root, requires: [exe, ...(spec.pack?.needs ?? []).map(f => abs(host, f))]};
  } else {
    const player = abs(host, spec.player);
    const port = request.port ?? DEFAULT_PORT;
    const query = [...(spec.query ?? []), ...(request.plain ? [] : spec.preset ?? []), ...queryFromExtras(request.extra)];
    run = {
      kind: "serve", server: spec.server, player, port, query,
      url: port ? buildUrl(port, query) : null,
      command: serverCommand(spec.server, player, port, host), cwd: host.root,
      requires: [host.path.join(player, "index.html"), ...(spec.pack?.needs ?? []).map(f => abs(host, f))],
    };
    if (!port) notes.push("A free port is chosen at launch.");
  }
  // ok means the plan is valid. ready means no step is blocked by a missing
  // tool. It stays true when an existing build is reused, as notes explain.
  return {ok: true, ready, target: request.target, title: target.title, mode, platform: host.platform, root: host.root, missing, notes, steps, run};
}

// ---------- process launching ----------

// Node refuses to start .bat and .cmd files without a shell. Run them through
// cmd.exe with every argument quoted. Characters that cmd still expands
// inside quotes are rejected instead of escaped.
export function commandSpec(command, host, cwd = host.root) {
  const [file, ...args] = command;
  if (host.platform === "win32" && /\.(?:bat|cmd)$/i.test(file)) {
    for (const arg of command)
      if (/["%\r\n\0]|\\$/.test(arg))
        throw new DevError(`Refusing to pass ${JSON.stringify(arg)} through cmd.exe.`,
          {hint: "Remove quotes, percent signs and trailing backslashes, or put an .exe build of the tool on PATH."});
    const shell = envGet(host, "ComSpec") || host.path.join(envGet(host, "SystemRoot") || "C:\\Windows", "System32", "cmd.exe");
    const line = command.map(a => `"${a}"`).join(" ");
    return {file: shell, args: ["/d", "/s", "/v:off", "/c", `"${line}"`], cwd, verbatim: true};
  }
  return {file, args, cwd, verbatim: false};
}

export function formatCommand(command, host) {
  const p = host.path;
  return command.map((arg, i) => {
    let shown = relDisplay(host, arg);
    // Programs found on PATH read better by name. Files in the checkout stay relative.
    if (i === 0 && arg === host.execPath) shown = "node";
    else if (i === 0 && shown === arg && p.isAbsolute(arg)) shown = p.basename(arg).replace(/\.(?:exe|cmd|bat|com)$/i, "");
    if (!/[\s"'&|<>^%!();$`*?]/.test(shown) && shown !== "") return shown;
    return host.platform === "win32" ? `"${shown.replace(/"/g, '\\"')}"` : `'${shown.replace(/'/g, "'\\''")}'`;
  }).join(" ");
}

export function describeExit({code, signal}) {
  if (signal) return `signal ${signal}`;
  if (Number.isInteger(code) && (code < 0 || code > 255)) return `code 0x${(code >>> 0).toString(16).toUpperCase().padStart(8, "0")}`;
  return `code ${code}`;
}

const normalizeExit = code => Number.isInteger(code) && code >= 0 && code <= 255 ? code : 1;

async function launch(host, command) {
  const spec = commandSpec(command, host);
  try {
    return await host.run(spec);
  } catch (error) {
    throw new DevError(`Could not start ${formatCommand(command, host)} (${error.code ?? error.message}).`,
      {hint: error.code === "ENOENT" ? "Check that the program exists and PATH is current." : ""});
  }
}

function portError(error, port) {
  if (error.code === "EADDRINUSE")
    return new DevError(`Port ${port} is already in use on ${LOOPBACK}.`, {hint: `Rerun with --port ${port < 65535 ? port + 1 : 8081}, or --port 0 for a free port.`});
  if (error.code === "EACCES")
    return new DevError(`Permission denied for port ${port} on ${LOOPBACK}.`, {hint: "Choose a port above 1023, or --port 0."});
  return new DevError(`Cannot listen on ${LOOPBACK}:${port} (${error.code ?? error.message}).`);
}

export async function execute(plan, host) {
  if (!plan.ready) throw new DevError(`Cannot launch ${plan.target} with missing tools (${plan.missing.map(m => m.label).join(", ")}).`, {hint: plan.missing.flatMap(m => m.hint)});
  for (const step of plan.steps) {
    if (step.status !== "build") continue;
    if (!step.command) throw new DevError(`${step.label} has no command to run.`);
    host.out(paint(host, "dim", `> ${formatCommand(step.command, host)}`));
    const result = await launch(host, step.command);
    if (result.interrupted) return 130;
    if (result.code !== 0) {
      const fallback = step.produces.every(f => host.isFile(f));
      throw new DevError(`${step.label} failed with ${describeExit(result)}.`, {
        hint: [
          fallback
            ? `Fix the first error above, or launch the existing build with ${launcher(host)} ${plan.target}${plan.mode === "web" ? " --web" : ""} --no-build`
            : "Fix the first error above and rerun.",
          ...(step.recovery ?? []),
        ],
      });
    }
    const absent = step.produces.find(f => !host.isFile(f));
    if (absent) throw new DevError(`${step.label} finished but ${relDisplay(host, absent)} is missing.`,
      {hint: "Check the build output above. A different CMake generator may place files elsewhere."});
  }

  const absent = plan.run.requires.find(f => !host.isFile(f));
  if (absent) throw new DevError(`${relDisplay(host, absent)} is missing.`, {hint: `Run ${launcher(host)} ${plan.target} without --no-build.`});

  if (plan.run.kind === "native") {
    host.out(paint(host, "dim", `> ${formatCommand(plan.run.command, host)}`));
    const result = await launch(host, plan.run.command);
    if (result.code === 0) return 0;
    if (result.interrupted) return 130;
    host.err(paint(host, "red", `${host.path.basename(plan.run.command[0])} exited with ${describeExit(result)}.`));
    return normalizeExit(result.code);
  }

  let port;
  try {
    port = await host.reservePort(plan.run.port);
  } catch (error) {
    throw portError(error, plan.run.port);
  }
  const command = serverCommand(plan.run.server, plan.run.player, port, host);
  host.serving?.(buildUrl(port, plan.run.query));
  host.out(paint(host, "dim", `> ${formatCommand(command, host)}`));
  host.out(`${paint(host, "green", "Open")} ${paint(host, "bold", buildUrl(port, plan.run.query))} in desktop Chromium with WebGPU. Press Ctrl+C to stop the server.`);
  const result = await launch(host, command);
  if (result.interrupted) {
    host.out("Server stopped.");
    return 0;
  }
  if (result.code === 0) return 0;
  host.err(paint(host, "red", `The web server exited with ${describeExit(result)}.`));
  return normalizeExit(result.code);
}

// ---------- output ----------

const COLORS = {bold: [1, 22], dim: [2, 22], red: [31, 39], green: [32, 39], yellow: [33, 39], cyan: [36, 39]};
function paint(host, color, text) {
  if (!host.color) return text;
  const [open, close] = COLORS[color];
  return `\x1b[${open}m${text}\x1b[${close}m`;
}

export function formatPlan(plan, host) {
  const lines = [`${paint(host, "bold", plan.target)} ${plan.title} (${plan.mode})`];
  if (!plan.ready) lines.push(`  ${paint(host, "yellow", "warn ")}  Preview only. This launch fails until the missing tools below are available.`);
  for (const gap of plan.missing) {
    lines.push(`  ${paint(host, "yellow", "needs")}  ${gap.label}${gap.detail ? ` (${gap.detail})` : ""}`);
    for (const hint of gap.hint) lines.push(`         ${hint}`);
  }
  for (const note of plan.notes) lines.push(`  ${paint(host, "yellow", "note ")}  ${note}`);
  for (const step of plan.steps) {
    if (step.status !== "reuse") lines.push(`  ${paint(host, "cyan", "build")}  ${formatCommand(step.command, host)}`);
    else lines.push(`  ${paint(host, "cyan", "reuse")}  ${step.produces.map(f => relDisplay(host, f)).join(", ")} (${step.reason})`);
  }
  if (plan.run.kind === "native") lines.push(`  ${paint(host, "cyan", "run  ")}  ${formatCommand(plan.run.command, host)}`);
  else {
    lines.push(`  ${paint(host, "cyan", "serve")}  ${formatCommand(plan.run.command, host)}`);
    lines.push(`  ${paint(host, "cyan", "open ")}  ${plan.run.url ?? buildUrl("<free port>", plan.run.query)}`);
  }
  return lines.join("\n");
}

function modesOf(target) {
  return ["native", "web"].filter(mode => target[mode]);
}

export function usage(host) {
  const dev = launcher(host);
  const players = Object.entries(TARGETS)
    .map(([name, t]) => `  ${name.padEnd(14)}${t.title}, ${modesOf(t).join(" and ")}`);
  return [
    "RaySynapse dev launcher",
    "",
    "Usage",
    `  ${dev}                       Open the menu in a terminal, also make start`,
    `  ${dev} <player> [options] [-- player arguments]`,
    `  ${dev} new <folder>          Start your own game from a small template`,
    `  ${dev} list | doctor | help [player]`,
    "",
    "Players",
    ...players,
    "",
    "Options",
    "  --native      Launch the Windows Direct3D 12 player, the default on Windows",
    "  --web         Build the WebGPU player and serve it on 127.0.0.1",
    "  --port N      Web server port, 0 picks a free port (default 8080, implies --web)",
    "  --no-build    Reuse the existing build without running make",
    "  --plain       Drop the player's default preset arguments",
    "  --dry-run     Print the build and launch commands and any missing tools, run nothing",
    "  --json        Print the plan as JSON, implies --dry-run",
    "  -h, --help    Show help for dev or one player",
    "",
    "Examples",
    `  ${dev} fire`,
    `  ${dev} fire --web --port 8081`,
    `  ${dev} fire --no-build -- --wind 0.8`,
    `  ${dev} night-shift -- --fps`,
    `  ${dev} cosmos --dry-run`,
    `  ${dev} doctor`,
    "",
    "Exit status is 0 on success, 1 for build or launch failures, 2 for usage errors,",
    "otherwise the player's own exit code. See docs/dev.md.",
  ].join("\n");
}

export function targetHelp(name, host, makeTargets = null) {
  const t = TARGETS[name];
  const dev = launcher(host);
  const status = make => !makeTargets ? "" : makeTargets.has(make)
    ? (makeTargets.get(make) ? `\n             make help says ${makeTargets.get(make)}` : "")
    : "\n             This Makefile has no such target yet.";
  const lines = [`${paint(host, "bold", name)}  ${t.title}`, `  ${t.summary}`];
  if (t.aliases.length) lines.push(`  Aliases    ${t.aliases.join(", ")}`);
  if (t.native) {
    const args = [...(t.native.args ?? []), ...(t.native.preset ?? [])];
    lines.push(`  Native     make ${t.native.make}, then ${[t.native.exe, ...args].join(" ")}${status(t.native.make)}`);
  } else lines.push(`  Native     none. ${t.nativeHint ?? ""}`.trimEnd());
  if (t.web) {
    const query = [...(t.web.query ?? []), ...(t.web.preset ?? [])];
    lines.push(`  Web        make ${t.web.make}, then serve ${t.web.player} at ${buildUrl(DEFAULT_PORT, query)}${status(t.web.make)}`);
  }
  const source = t.native ?? t.web;
  const prepared = source.prepared ?? source.pack?.prepared;
  if (prepared) lines.push(`  Prepared   ${prepared.script} creates the ${prepared.label} with Blender once, then reuses matching files`);
  if (t.native?.preset || t.web?.preset) lines.push("  Preset     dropped with --plain");
  if (t.guide) lines.push(`  Guide      ${t.guide}`);
  lines.push("", "Examples", `  ${dev} ${name}`, `  ${dev} ${name} --dry-run`);
  if (t.native && t.web) lines.push(`  ${dev} ${name} --web --port 0`);
  return lines.join("\n");
}

export function listTargets(host, ctx = createContext(host)) {
  return Object.entries(TARGETS).map(([name, t]) => ({
    name, title: t.title, aliases: t.aliases, guide: t.guide ?? null,
    modes: modesOf(t).map(mode => {
      const spec = t[mode];
      const artifact = abs(host, mode === "native" ? spec.exe : spec.player + "/index.html");
      return {
        mode, make: spec.make,
        makeTarget: ctx.makeTargets.has(spec.make),
        description: ctx.makeTargets.get(spec.make) || null,
        artifact, built: host.isFile(artifact),
      };
    }),
  }));
}

function formatList(rows, host) {
  const lines = ["Players and the make targets behind them", ""];
  for (const row of rows) {
    lines.push(`${paint(host, "bold", row.name.padEnd(14))}${row.title}${row.aliases.length ? ` (also ${row.aliases.join(", ")})` : ""}`);
    for (const m of row.modes) {
      const state = !m.makeTarget ? paint(host, "yellow", "make target missing") : m.built ? paint(host, "green", "built") : "not built";
      lines.push(`  ${m.mode.padEnd(8)}make ${m.make.padEnd(18)}${state}${m.description ? `  ${paint(host, "dim", m.description)}` : ""}`);
    }
  }
  lines.push("", `Run ${launcher(host)} help <player> for details or make help for every make target.`);
  return lines.join("\n");
}

export async function doctor(host, ctx = createContext(host)) {
  const probe = ctx.probe;
  const tools = Object.values(probe).map(t => ({...t}));
  const msvc = probe.msvc;
  const visualStudio = host.platform === "win32" && !msvc.ok ? host.findVisualStudio?.() ?? null : null;
  let portFree = null;
  try {
    await host.reservePort(DEFAULT_PORT);
    portFree = true;
  } catch {
    portFree = false;
  }
  const players = [];
  for (const [name, t] of Object.entries(TARGETS))
    for (const mode of modesOf(t)) {
      const request = {target: name, native: mode === "native", web: mode === "web", port: undefined, noBuild: false, plain: false, extra: []};
      try {
        const plan = planRun(request, host, ctx);
        const reused = plan.steps.some(s => s.status === "reuse");
        players.push({name, mode, status: reused ? "existing build" : "can build", detail: ""});
      } catch (error) {
        players.push({name, mode, status: "blocked", detail: error.message});
      }
    }
  return {ok: true, node: host.nodeVersion, platform: host.platform, root: host.root, tools, visualStudio, port: {number: DEFAULT_PORT, free: portFree}, players};
}

export function formatDoctor(report, host) {
  const lines = [`RaySynapse dev doctor on ${report.platform} with Node ${report.node}`, "", "Tools"];
  for (const tool of report.tools) {
    const state = tool.ok ? paint(host, "green", "ok     ") : tool.optional ? paint(host, "yellow", "absent ") : paint(host, "red", "missing");
    const where = tool.path ? relDisplay(host, tool.path) : "";
    lines.push(`  ${tool.label.padEnd(20)}${state} ${[where, tool.detail].filter(Boolean).join("  ")}`);
  }
  if (report.visualStudio) lines.push(`  Visual Studio found at ${report.visualStudio}. ${msvcHint(host)[0]}`);
  lines.push(`  ${`Port ${report.port.number}`.padEnd(20)}${report.port.free ? paint(host, "green", "free") : paint(host, "yellow", "in use, pass --port 0")}`);
  lines.push("", "Players");
  for (const p of report.players) {
    const state = p.status === "can build" ? paint(host, "green", p.status) : p.status === "blocked" ? paint(host, "red", p.status) : paint(host, "yellow", p.status);
    lines.push(`  ${p.name.padEnd(14)}${p.mode.padEnd(8)}${state}${p.detail ? `  ${p.detail}` : ""}`);
  }
  return lines.join("\n");
}

// ---------- entry ----------

export function checkNode(host) {
  const major = Number.parseInt(String(host.nodeVersion), 10);
  if (!(major >= MIN_NODE))
    throw new DevError(`Node.js ${MIN_NODE} or newer is required, found ${host.nodeVersion}.`, {hint: "Install Node.js 24 LTS and rerun."});
}

function reportError(error, host, json) {
  if (json) {
    host.out(JSON.stringify({ok: false, error: error.message, hint: error.hint, code: error.code}, null, 2));
    return;
  }
  host.err(paint(host, "red", error.message));
  for (const hint of error.hint) host.err(`  ${hint}`);
}

const openMenu = async host => (await import("./launcher/app.mjs")).open(host);

export async function main(argv, host = createHost()) {
  const json = argv.slice(0, argv.indexOf("--") < 0 ? argv.length : argv.indexOf("--")).includes("--json");
  try {
    checkNode(host);
    const request = parseCommandLine(argv);
    if (request.command === "help") {
      if (request.json) throw usageError("Help has no JSON form.", "Use dev list --json.");
      if (request.bare && host.interactive) return await openMenu(host);
      let makeTargets = null;
      try {
        if (request.target) makeTargets = loadMakeTargets(host);
      } catch {
        // Help still works without a readable Makefile.
      }
      host.out(request.target ? targetHelp(request.target, host, makeTargets) : usage(host));
      return 0;
    }
    if (request.command === "start") {
      if (host.interactive) return await openMenu(host);
      host.out(formatList(listTargets(host), host));
      host.err("The menu needs an interactive terminal. Run one player directly, for example dev orbit.");
      return 0;
    }
    if (request.command === "list") {
      const rows = listTargets(host);
      host.out(request.json ? JSON.stringify({ok: true, players: rows}, null, 2) : formatList(rows, host));
      return 0;
    }
    if (request.command === "doctor") {
      await host.prepare?.();
      const report = await doctor(host);
      host.out(request.json ? JSON.stringify(report, null, 2) : formatDoctor(report, host));
      return 0;
    }
    if (request.command === "new") {
      const {createProject} = await import("../examples/starter/create.mjs");
      try {
        const {folder, title, renderer, local} = createProject(request.folder);
        (await import("./projects.mjs")).remember(host, folder);
        if (request.json) {
          host.out(JSON.stringify({
            ok: true,
            command: "new",
            project: folder,
            title,
            renderer: {repository: renderer.repository, revision: renderer.revision, local: local ? host.path.resolve(local) : null},
            problems: [],
          }, null, 2));
          return 0;
        }
        const dev = host.platform === "win32" ? "./dev.cmd" : "./dev";
        host.out([`Created ${title} in ${folder}`, "", `  cd "${folder}"`, `  ${dev}                  Build and play`,
          `  ${dev} --web            Play in the browser`, `  ${dev} check --json     Build and verify headless`,
          `  ${dev} package          Write dist/ to share`, "",
          "Edit main.cpp. Put models in models/ and name the player in game.json. See README.md and AGENTS.md there."].join("\n"));
        return 0;
      } catch (error) {
        if (error.user && request.json) {
          host.out(JSON.stringify({
            ok: false,
            command: "new",
            stage: "setup",
            problems: [{code: "RS-SETUP-PROJECT-DIR", stage: "setup", message: error.message, fix: "Choose a new or empty folder outside the RaySynapse checkout."}],
          }, null, 2));
          return 1;
        }
        throw error.user ? new DevError(error.message) : error;
      }
    }
    if (!request.noBuild) await host.prepare?.({download: !request.dryRun});
    const plan = planRun(request, host);
    if (request.json) {
      host.out(JSON.stringify(plan, null, 2));
      return 0;
    }
    host.out(formatPlan(plan, host));
    if (request.dryRun) return 0;
    return await execute(plan, host);
  } catch (error) {
    if (error instanceof ToolError) error = new DevError(error.summary, {hint: error.hints});
    if (error instanceof DevError) {
      reportError(error, host, json);
      return error.code;
    }
    reportError(new DevError(`unexpected failure ${error.stack ?? error}`), host, json);
    return 1;
  }
}

export function createHost() {
  const platform = process.platform;
  const p = platform === "win32" ? path.win32 : path.posix;
  const root = p.resolve(fileURLToPath(new URL("..", import.meta.url)));
  let visualStudio, active;
  // vswhere runs without a shell and only when a hint needs the install path.
  const locateVisualStudio = () => {
    if (platform !== "win32") return null;
    const programs = envGet(host, "ProgramFiles(x86)") || "C:\\Program Files (x86)";
    const vswhere = p.join(programs, "Microsoft Visual Studio", "Installer", "vswhere.exe");
    if (!host.isFile(vswhere)) return null;
    try {
      const out = execFileSync(vswhere, ["-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath", "-utf8"],
        {encoding: "utf8", windowsHide: true, timeout: 10000, stdio: ["ignore", "pipe", "ignore"]});
      return out.split(/\r?\n/)[0].trim() || null;
    } catch {
      return null;
    }
  };
  const host = {
    platform, path: p, root, env: {...process.env},
    interactive: Boolean(process.stdin.isTTY && process.stdout.isTTY) && process.env.TERM !== "dumb",
    execPath: process.execPath, nodeVersion: process.versions.node,
    color: Boolean(process.stdout.isTTY) && !("NO_COLOR" in process.env) && process.env.TERM !== "dumb",
    isFile(file) {
      try { return statSync(file).isFile(); } catch { return false; }
    },
    isExecutable(file) {
      try {
        if (!statSync(file).isFile()) return false;
        if (platform !== "win32") accessSync(file, constants.X_OK);
        return true;
      } catch {
        return false;
      }
    },
    mtime(file) {
      try { return statSync(file).mtime; } catch { return null; }
    },
    readText: file => readFileSync(file, "utf8"),
    readdir: dir => readdirSync(dir),
    findVisualStudio() {
      if (visualStudio !== undefined) return visualStudio;
      return visualStudio = locateVisualStudio();
    },
    reservePort(port) {
      return new Promise((resolve, reject) => {
        const server = createServer();
        server.unref();
        server.once("error", reject);
        server.listen(port, LOOPBACK, () => {
          const actual = server.address().port;
          server.close(() => resolve(actual));
        });
      });
    },
    run(spec) {
      return new Promise((resolve, reject) => {
        let interrupted = false, settled = false;
        const child = spawn(spec.file, spec.args, {cwd: spec.cwd, env: host.env, stdio: "inherit", windowsVerbatimArguments: spec.verbatim, windowsHide: false});
        // The terminal already delivers Ctrl+C to the child. Wait for it to
        // exit so the player's own status is reported.
        const onInterrupt = () => { interrupted = true; };
        const onTerminate = () => { interrupted = true; child.kill(); };
        process.on("SIGINT", onInterrupt);
        process.on("SIGTERM", onTerminate);
        const finish = () => {
          process.off("SIGINT", onInterrupt);
          process.off("SIGTERM", onTerminate);
        };
        child.once("error", error => {
          if (settled) return;
          settled = true;
          finish();
          reject(error);
        });
        child.once("exit", (code, signal) => {
          if (settled) return;
          settled = true;
          finish();
          resolve({code, signal, interrupted});
        });
      });
    },
    // Put installed compilers on PATH once, so no developer shell is needed.
    // A download only happens for a build.
    prepare({download = false, log = host.out} = {}) {
      active ??= activate(host.env).then(env => { host.env = env; });
      return active.then(async () => {
        if (!download || which("slangc", host.env)) return;
        const folder = p.dirname(await fetchSlang(host.env, log));
        const key = Object.keys(host.env).find(name => name.toUpperCase() === "PATH") ?? "PATH";
        host.env[key] += p.delimiter + folder;
      });
    },
    out: text => process.stdout.write(text + "\n"),
    err: text => process.stderr.write(text + "\n"),
  };
  return host;
}

const invoked = (() => {
  try {
    return Boolean(process.argv[1]) && realpathSync(process.argv[1]) === realpathSync(fileURLToPath(import.meta.url));
  } catch {
    return false;
  }
})();
if (invoked) main(process.argv.slice(2)).then(code => { process.exitCode = code; });
