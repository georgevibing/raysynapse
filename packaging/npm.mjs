// Test and publish the TypeScript package. See docs/releases.md.
//   node packaging/npm.mjs check <file.tgz | raysynapse@version>   Install it in a new project, compile strictly and bundle.
//                                                        --play   Also take a screenshot of a new game. Needs a browser.
//   node packaging/npm.mjs publish <file.tgz>                      Publish that file. .github/workflows/npm.yml runs this.
import {execFileSync, spawnSync} from "node:child_process";
import {createHash} from "node:crypto";
import {cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync} from "node:fs";
import {tmpdir} from "node:os";
import {basename, dirname, join, resolve} from "node:path";
import {gunzipSync} from "node:zlib";
import {channel, names, npmTag} from "./names.mjs";
import {untar} from "./release.mjs";

const root = resolve(import.meta.dirname, "..");
// npm and its commands are scripts on Windows, so they run through the shell. No argument contains untrusted text.
const npm = (command, cwd) => {
  const done = spawnSync("npm " + command, {cwd, shell: true, encoding: "utf8"});
  if (done.status !== 0) throw new Error(`npm ${command.split(" ")[0]} failed\n${done.stdout}${done.stderr}`);
  return done.stdout;
};
const manifest = file => JSON.parse(untar(gunzipSync(readFileSync(file))).find(entry => entry.name === "package/package.json").data);

// A Vite version as in a new project, and the last TypeScript version without WebGPU types.
const tools = {vite: "8.4.5", typescript: "5.9.3"};
export function check(what, play = false) {
  const from = existsSync(what) ? "file:" + resolve(what).split("\\").join("/") : /^raysynapse@([\w.-]+)$/.exec(what)?.[1];
  if (!from) throw new Error("Name the package file, or a version such as raysynapse@0.2.0");
  const folder = mkdtempSync(join(tmpdir(), "raysynapse-npm-"));
  try {
    writeFileSync(join(folder, "package.json"), JSON.stringify({name: "app", private: true, type: "module", dependencies: {raysynapse: from}, devDependencies: tools}));
    npm("install --prefer-online --no-audit --no-fund", folder);
    const library = join(folder, "node_modules/raysynapse"), {version, dependencies} = JSON.parse(readFileSync(join(library, "package.json"), "utf8"));
    if (dependencies) throw new Error("The package must not have dependencies. Found " + Object.keys(dependencies).join(", "));
    for (const file of ["README.md", "NOTICES.md", "LICENSE", "licenses/emscripten-license.txt", "licenses/draco3dgltf-license.txt", "licenses/sound-readers-license.txt", "licenses/speech-credits.txt", "licenses/navigation-license.txt", "licenses/physics-license.txt", "licenses/contact-shadows-license.txt"])
      if (!existsSync(join(library, file))) throw new Error("The package does not contain " + file);

    // Server-side rendering: every import works without a browser, each create function fails with a RaySynapseError,
    // and nothing is downloaded.
    writeFileSync(join(folder, "server.mjs"), `globalThis.fetch = () => { throw Error("It downloaded something"); };
      const {checkSupport, createRenderer} = await import("raysynapse");
      const support = await checkSupport();
      const {createSounds} = await import("raysynapse/sound");
      await createSounds().then(() => { throw Error("It made a mixer"); }, error => { if (error.code !== "unsupported") throw error; });
      const {createDevices} = await import("raysynapse/input");
      await createDevices({canvas: null}).then(() => { throw Error("It made devices"); }, error => { if (error.code !== "unsupported") throw error; });
      const {openSaves} = await import("raysynapse/save");
      await openSaves({game: "a"}).then(() => { throw Error("It opened saves"); }, error => { if (error.code !== "unsupported") throw error; });
      const {createMap} = await import("raysynapse/navigation");
      await createMap().then(() => { throw Error("It made a map"); }, error => { if (error.code !== "unsupported") throw error; });
      const {createWorld} = await import("raysynapse/physics");
      await createWorld().then(() => { throw Error("It made a world"); }, error => { if (error.code !== "unsupported") throw error; });
      const {createGraph} = await import("raysynapse/animation");
      await createGraph({}, {}).then(() => { throw Error("It made a graph"); }, error => { if (error.name !== "RaySynapseError") throw error; });
      const {createParticles} = await import("raysynapse/particles");
      await createParticles(null).then(() => { throw Error("It made particles"); }, error => { if (error.name !== "RaySynapseError") throw error; });
      if (support.ok || !support.title || !support.steps.length) throw Error("No help without WebGPU: " + JSON.stringify(support));
      await createRenderer({canvas: null}).then(() => { throw Error("It made a renderer"); }, error => { if (error.name !== "RaySynapseError") throw error; });`);
    execFileSync(process.execPath, ["server.mjs"], {cwd: folder});

    mkdirSync(join(folder, "src"));
    for (const file of ["main.ts", "controls.ts"]) cpSync(join(root, "examples/typescript", file), join(folder, "src", file));
    writeFileSync(join(folder, "index.html"), readFileSync(join(root, "examples/typescript/index.html"), "utf8").replace("./main.ts", "/src/main.ts"));
    writeFileSync(join(folder, "tsconfig.json"), JSON.stringify({compilerOptions: {target: "ES2022", module: "ESNext", moduleResolution: "Bundler",
      lib: ["ES2022", "DOM", "DOM.Iterable"], types: [], strict: true, exactOptionalPropertyTypes: true, noUncheckedIndexedAccess: true, skipLibCheck: false, noEmit: true}, include: ["src"]}));
    npm("exec -- tsc -p .", folder);
    npm("exec -- vite build", folder);
    const built = readdirSync(join(folder, "dist/assets"));
    for (const part of [/^raysynapse-(?!sound|input|save|navigation|physics|animation|particles).*\.wasm$/, /^raysynapse-sound-.*\.wasm$/, /^raysynapse-input-.*\.wasm$/, /^base-.*\.json$/, /^gltf-worker-.*\.js$/, /^draco_decoder-.*\.wasm$/, /^draco_decoder-.*\.js$/, /^usd-.*\.js$/, /^tangents-.*\.wasm$/])
      if (!built.some(file => part.test(file))) throw new Error("The Vite build has no file that matches " + part);

    // The command line tool in a new project. `shot` needs a GPU and is tested by recipes.page.test.mjs.
    if (!npm("exec -- raysynapse docs glowing sign", folder).includes("emissive")) throw new Error("raysynapse docs found no guide with \"emissive\" for \"glowing sign\"");
    const game = join(folder, "game");
    npm("exec -- raysynapse new game", folder);
    const own = JSON.parse(readFileSync(join(game, "package.json"), "utf8"));
    own.dependencies.raysynapse = from;
    writeFileSync(join(game, "package.json"), JSON.stringify(own));
    npm("install --prefer-online --no-audit --no-fund", game);
    // Surface shaders of the game, first with an error. slangc comes from PATH or from its release page.
    const shader = join(game, "src/dissolve.slang"), good = readFileSync(join(root, "examples/starter/template/shaders/dissolve.slang"), "utf8");
    writeFileSync(shader, good.replace("float amount = i.parameters.x;", "float amount = i.parameters.q;"));
    const wrong = spawnSync("npm exec -- raysynapse shaders", {cwd: game, shell: true, encoding: "utf8"});
    if (wrong.status === 0 || !/dissolve\.slang:\d+:\d+: /.test(wrong.stderr)) throw new Error("raysynapse shaders did not report the file and line of a shader error\n" + wrong.stdout + wrong.stderr);
    writeFileSync(shader, good);
    console.log(npm("exec -- raysynapse shaders", game));
    npm("run build", game);
    if (!existsSync(join(game, "dist/shaders.json"))) throw new Error("The build of the new game has no dist/shaders.json");
    if (!readFileSync(join(game, "AGENTS.md"), "utf8").includes("raysynapse:start") || !existsSync(join(game, "node_modules/raysynapse/AGENTS.md"))) throw new Error("A new game needs the RaySynapse section in AGENTS.md, and the package needs its own AGENTS.md");
    if (play) {
      const {stdout, stderr} = spawnSync("npm exec -- raysynapse shot start --timeout 120", {cwd: game, shell: true, encoding: "utf8"}), said = stdout + stderr;
      console.log(said);
      // Without a GPU, the output has to name that as the reason.
      if (!/^ok$/m.test(said) && !/WebGPU|graphics/.test(said)) throw new Error("raysynapse shot neither captured the new game nor reported a missing GPU");
    }
    return version;
  } finally {
    rmSync(folder, {recursive: true, force: true});
  }
}

async function publish(file) {
  const {name, version} = manifest(file), bytes = readFileSync(file);
  if (name !== "raysynapse" || !channel(version) || basename(file) !== names(version).npm) throw new Error(`${file} is not a release package. Expected raysynapse in a file named ${names(version).npm}`);
  const sums = readFileSync(join(dirname(resolve(file)), names(version).sums), "utf8");
  if (!sums.split("\n").includes(createHash("sha256").update(bytes).digest("hex") + "  " + basename(file))) throw new Error(`${names(version).sums} does not list ${basename(file)} with its SHA-256`);
  const reply = await fetch("https://registry.npmjs.org/raysynapse");
  if (reply.status === 404) {
    console.log("::warning::raysynapse is not on npm yet. npm lets only a person publish the first version. Follow docs/releases.md#the-first-npm-release, then run this workflow again.");
    return false;
  }
  if (!reply.ok) throw new Error("The npm registry returned HTTP " + reply.status);
  const known = await reply.json(), old = known.versions[version];
  if (old) {
    if (old.dist.integrity !== "sha512-" + createHash("sha512").update(bytes).digest("base64")) throw new Error(`npm has raysynapse ${version} with different content. A published version cannot be changed. Release a new version`);
    console.log(`raysynapse ${version} is already on npm with the same content.`);
    return true;
  }
  const tag = npmTag(version, known["dist-tags"].latest);
  console.log(npm(`publish ${names(version).npm} --access public --tag ${tag}`, dirname(resolve(file))));
  console.log(`Published raysynapse ${version} as ${tag}.`);
  return true;
}

if (process.argv[1] && resolve(process.argv[1]) === resolve(import.meta.filename)) {
  const [command, what, more] = process.argv.slice(2);
  try {
    if (command === "check" && what) console.log(`ok raysynapse ${check(what, more === "--play")} installs, compiles in strict mode, bundles, creates a new game and reports missing WebGPU`);
    else if (command === "publish" && what) {
      const done = await publish(what);
      if (process.env.GITHUB_OUTPUT) writeFileSync(process.env.GITHUB_OUTPUT, `done=${done}\n`, {flag: "a"});
    } else {
      console.error("Usage: node packaging/npm.mjs check <file.tgz | raysynapse@version> [--play] | publish <file.tgz>");
      process.exit(2);
    }
  } catch (error) {
    console.error(error.message);
    process.exit(1);
  }
}
