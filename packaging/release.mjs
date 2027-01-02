// Assemble every file a release attaches, from one tested commit. See docs/releases.md.
//   node packaging/release.mjs version <version>     Write the next version everywhere the current release is named.
//   node packaging/release.mjs web <viewer build>   Only the web ZIP, to record its SHA-256 in packaging/viewer.json.
//   node packaging/release.mjs <viewer build>       All assets and SHA256SUMS.txt in out/release, from a clean checkout.
// <viewer build> is the folder the WebGPU model viewer was built in. It holds player/ and CMakeCache.txt.
// The TypeScript package comes from the npm/ folder beside it, which make npm fills with the same BUILD.
import {execFileSync} from "node:child_process";
import {createHash} from "node:crypto";
import {existsSync, mkdirSync, readFileSync, readdirSync, rmSync, statSync, writeFileSync} from "node:fs";
import {dirname, join, relative, resolve} from "node:path";
import {crc32, deflateRawSync} from "node:zlib";
import {channel, label, names, nextNames, published} from "./names.mjs";

const root = resolve(import.meta.dirname, "..");
const git = (...args) => execFileSync("git", args, {cwd: root, maxBuffer: 1024 * 1024 * 1024});
const sha256 = data => createHash("sha256").update(data).digest("hex");

// A ZIP with the same bytes on every computer: sorted paths, one fixed time, the smaller of stored or deflated.
const time = ((2026 - 1980) << 9) | (1 << 5) | 1;
export function zip(files) {
  const sorted = [...files].sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0));
  const seen = new Set(), local = [], central = [];
  let offset = 0;
  for (const {name, data, executable} of sorted) {
    if (seen.has(name.toLowerCase())) throw new Error("The archive has two files with the name " + name + ". Case is ignored.");
    seen.add(name.toLowerCase());
    const path = Buffer.from(name, "utf8"), crc = crc32(data) >>> 0;
    const deflated = data.length ? deflateRawSync(data, {level: 9}) : data;
    const packed = deflated.length < data.length, body = packed ? deflated : data;
    const head = Buffer.alloc(30);
    head.writeUInt32LE(0x04034b50, 0); head.writeUInt16LE(20, 4); head.writeUInt16LE(0x0800, 6);
    head.writeUInt16LE(packed ? 8 : 0, 8); head.writeUInt16LE(0, 10); head.writeUInt16LE(time, 12);
    head.writeUInt32LE(crc, 14); head.writeUInt32LE(body.length, 18); head.writeUInt32LE(data.length, 22);
    head.writeUInt16LE(path.length, 26);
    local.push(head, path, body);
    const entry = Buffer.alloc(46);
    entry.writeUInt32LE(0x02014b50, 0); entry.writeUInt16LE((3 << 8) | 20, 4); entry.writeUInt16LE(20, 6);
    entry.writeUInt16LE(0x0800, 8); entry.writeUInt16LE(packed ? 8 : 0, 10); entry.writeUInt16LE(0, 12);
    entry.writeUInt16LE(time, 14); entry.writeUInt32LE(crc, 16); entry.writeUInt32LE(body.length, 20);
    entry.writeUInt32LE(data.length, 24); entry.writeUInt16LE(path.length, 28);
    entry.writeUInt32LE(((executable ? 0o100755 : 0o100644) << 16) >>> 0, 38); entry.writeUInt32LE(offset, 42);
    central.push(entry, path);
    offset += 30 + path.length + body.length;
  }
  const size = central.reduce((sum, part) => sum + part.length, 0);
  if (offset + size > 0xffffffff || sorted.length > 0xffff) throw new Error("The archive exceeds the limits of a ZIP without ZIP64: 4 GiB and 65535 files.");
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0); end.writeUInt16LE(sorted.length, 8); end.writeUInt16LE(sorted.length, 10);
  end.writeUInt32LE(size, 12); end.writeUInt32LE(offset, 16);
  return Buffer.concat([...local, ...central, end]);
}

// The files of a tar from git archive, with the long names and the executable bit it records.
export function untar(tar) {
  const files = [];
  let long = null;
  for (let at = 0; at + 512 <= tar.length;) {
    const head = tar.subarray(at, at + 512);
    if (head.every(byte => byte === 0)) break;
    const text = (from, size) => head.toString("utf8", from, from + size).split("\0")[0];
    const size = parseInt(text(124, 12).trim() || "0", 8), kind = String.fromCharCode(head[156] || 48);
    const body = tar.subarray(at + 512, at + 512 + size);
    at += 512 + Math.ceil(size / 512) * 512;
    if (kind === "g") continue;
    if (kind === "x") { long = /(?:^|\n)\d+ path=([^\n]*)\n/.exec(body.toString("utf8"))?.[1] ?? null; continue; }
    const name = long ?? (text(345, 155) ? text(345, 155) + "/" : "") + text(0, 100);
    long = null;
    if (kind === "5") continue;
    if (kind !== "0") throw new Error("The source archive has an entry that is neither a file nor a folder: " + name);
    files.push({name, data: Buffer.from(body), executable: (parseInt(text(100, 8), 8) & 0o111) !== 0});
  }
  return files;
}

// The repository at a commit, without line-ending conversion, so that the bytes are the same on every computer.
export function source(commit) {
  return zip(untar(git("-c", "core.autocrlf=false", "archive", "--format=tar", commit)));
}

// The licences of all libraries in a WebAssembly build of the renderer and in the Basis Universal transcoder. The
// caller adds the licence of the transcoder itself, because its location depends on the build.
export function licences(build, read) {
  const cache = readFileSync(join(build, "CMakeCache.txt"), "utf8");
  const set = name => new RegExp(`^${name}:[^=]*=(.+)$`, "m").exec(cache)?.[1].trim();
  const toolchain = set("CMAKE_TOOLCHAIN_FILE");
  if (!toolchain) throw new Error(build + " was not configured with Emscripten.");
  const emscripten = resolve(dirname(toolchain), "../../.."), port = join(emscripten, "cache/ports/emdawnwebgpu/emdawnwebgpu_pkg");
  const zstd = read("packaging/web/zstd-license.txt");
  // The prebuilt Basis Universal transcoder contains Zstandard 1.4.9. This is its licence, byte for byte.
  if (sha256(zstd) !== "2c1a7fa704df8f3a606f6fc010b8b5aaebf403f3aeec339a12048f1ba7331a0b")
    throw new Error("packaging/web/zstd-license.txt is not the Zstandard 1.4.9 licence. Check it out without line-ending conversion.");
  return [{name: "zstd-license.txt", data: zstd}, ...[
    ["glm-copying.txt", join(set("FETCHCONTENT_SOURCE_DIR_GLM") || join(build, "_deps/glm-src"), "copying.txt")],
    ["emscripten-license.txt", join(emscripten, "LICENSE")],
    ["emdawnwebgpu-webgpu-license.txt", join(port, "webgpu/src/LICENSE")],
    ["emdawnwebgpu-webgpu-cpp-license.txt", join(port, "webgpu_cpp/LICENSE")],
    ["musl-copyright.txt", join(emscripten, "system/lib/libc/musl/COPYRIGHT")],
    ["libcxx-license.txt", join(emscripten, "system/lib/libcxx/LICENSE.TXT")],
    ["libcxxabi-license.txt", join(emscripten, "system/lib/libcxxabi/LICENSE.TXT")],
    ["compiler-rt-license.txt", join(emscripten, "system/lib/compiler-rt/LICENSE.TXT")],
    ["libunwind-license.txt", join(emscripten, "system/lib/libunwind/LICENSE.TXT")],
    ["llvm-libc-license.txt", join(emscripten, "system/lib/llvm-libc/LICENSE.TXT")],
  ].map(([name, path]) => {
    if (!existsSync(path)) throw new Error("A required licence text is missing: " + path);
    return {name, data: readFileSync(path)};
  })];
}

// The WebGPU model viewer with the local server, the notices and the licence of everything built into it.
export function web(build, version, read) {
  const player = join(build, "player");
  if (!existsSync(join(player, "viewer.wasm"))) throw new Error("No viewer in " + player + ". Build it with make viewer-web in a clean folder.");
  const revision = readFileSync(join(player, "tool-revision.mjs"), "utf8");
  if (!revision.includes(`'raysynapse ${version}'`) && !revision.includes(`"raysynapse ${version}"`))
    throw new Error("The viewer in " + player + " was not built from version " + version + ".");
  const files = [];
  const walk = folder => {
    for (const name of readdirSync(folder)) {
      const path = join(folder, name);
      if (statSync(path).isDirectory()) walk(path);
      else files.push({name: relative(player, path).split("\\").join("/"), data: readFileSync(path)});
    }
  };
  walk(player);
  const add = (name, data) => files.push({name, data: Buffer.isBuffer(data) ? data : Buffer.from(data, "utf8")});
  add("LICENSE", read("LICENSE"));
  add("NOTICES.md", read("NOTICES.md"));
  // Relative links do not resolve outside the repository, so they become plain text.
  add("ASSETS.md", read("examples/model-viewer/ASSETS.md").toString("utf8").replace(/\[([^\]]+)\]\((?!https?:|mailto:)[^)]+\)/g, "$1"));
  add("serve.mjs", read("examples/model-viewer/serve.mjs"));
  const title = `RaySynapse ${version} - Local Web Playground`;
  add("GETTING-STARTED.txt", [
    title, "=".repeat(title.length), "",
    "Requirements:", "- Node.js 24 or newer", "- A browser with WebGPU enabled (for example Chrome or Edge)", "",
    "Start locally:", "1. Extract this archive into a new empty folder.", "2. Open a terminal in the extracted folder.", "3. Run:", "",
    "     node serve.mjs . 8080", "",
    "4. Open http://127.0.0.1:8080/ in your WebGPU browser.", "5. Press Ctrl+C in the terminal to stop the loopback server.", "",
    "Licenses and notices:", "- LICENSE        RaySynapse MIT license", "- NOTICES.md     Third-party license summary",
    "- ASSETS.md      Demo asset attribution and provenance",
    "- licenses/      Original redistribution notices from GLM, Emscripten,",
    "                 emdawnwebgpu, runtime libraries, Basis Universal",
    "                 and Zstandard", "",
  ].join("\n"));
  const basis = ["renderer", "raysynapse"].map(name => join(build, name, "device/basis-v1_50_0_2/LICENSE")).find(existsSync);
  if (!basis) throw new Error("The viewer in " + build + " was built without the Basis Universal transcoder.");
  add("licenses/basis-universal-license.txt", readFileSync(basis));
  for (const {name, data} of licences(build, read)) add("licenses/" + name, data);
  return zip(files);
}

// Replaces the version in all three spellings: plain, in a badge URL and as a label.
export function restamp(text, from, to) {
  const badge = version => version.replaceAll("-", "--");
  for (const [old, next] of [[from, to], [badge(from), badge(to)], [label(from), label(to)]])
    text = text.replace(new RegExp(old.replace(/[.*+?^${}()|[\]\\]/g, "\\$&") + "(?!\\d|--?(?:alpha|beta)\\.)", "g"), () => next);
  return text;
}

// Files that record earlier releases. A new version never rewrites them.
const history = /^(?:CHANGELOG\.md|docs\/progress\.md|docs\/roadmap\.md|pnpm-lock\.yaml|packaging\/release\.test\.mjs|packaging\/names\.mjs|tests\/fixtures\/golden\/README\.md|tools\/api-digest[^/]*|versions\/.*)$/;

function setVersion(next) {
  const text = file => readFileSync(join(root, file), "utf8"), old = JSON.parse(text("package.json")).version;
  if (!channel(next)) throw new Error(next + " is not an alpha, beta or stable version.");
  if (next === old) throw new Error("The version is already " + old + ".");
  const heading = /^## \[Unreleased\]\((.+)\/compare\/v(.+)\.\.\.HEAD\)$/m.exec(text("CHANGELOG.md"));
  if (heading?.[2] !== old) throw new Error("CHANGELOG.md needs an Unreleased section that compares with v" + old + ".");
  const badge = old.replaceAll("-", "--");
  const files = git("grep", "-l", "-I", "-F", "-e", old, "-e", badge, "-e", label(old)).toString().split("\n").filter(file => file && !history.test(file));
  const changed = files.filter(file => {
    const before = text(file), after = restamp(before, old, next);
    if (after !== before) writeFileSync(join(root, file), after);
    return after !== before;
  });
  for (const file of published) {
    const before = text(file), after = nextNames(before);
    if (after === before) continue;
    writeFileSync(join(root, file), after);
    if (!changed.includes(file)) changed.push(file);
  }
  writeFileSync(join(root, "CHANGELOG.md"), text("CHANGELOG.md").replace(heading[0], () =>
    `## [Unreleased](${heading[1]}/compare/v${next}...HEAD)\n\n## [${next}](${heading[1]}/releases/tag/v${next}) · ${new Date().toLocaleDateString("sv")}`));
  execFileSync(process.execPath, [join(root, "tools/tool-revision.mjs"), "--write"], {cwd: root, stdio: "ignore"});
  console.log(`${old} -> ${next} (${channel(next)})\n${[...changed, "CHANGELOG.md"].sort().join("\n")}\nReview the diff. packaging/viewer.json has the old SHA-256 until step 2 of docs/releases.md.`);
}

if (process.argv[1] && resolve(process.argv[1]) === resolve(import.meta.filename)) {
  const args = process.argv.slice(2), only = args[0] === "web";
  if (args[0] === "version" && args.length === 2) {
    setVersion(args[1]);
    process.exit(0);
  }
  const build = resolve(args[only ? 1 : 0] ?? "");
  if (args.length !== (only ? 2 : 1)) {
    console.error("Usage: node packaging/release.mjs version <version> | web <viewer build> | <viewer build>");
    process.exit(2);
  }
  const out = join(root, "out/release");
  if (only) {
    // Read the working folder, because the release commit does not exist yet.
    const version = JSON.parse(readFileSync(join(root, "package.json"), "utf8")).version, name = names(version).web;
    const archive = web(build, version, file => readFileSync(join(root, file)));
    mkdirSync(out, {recursive: true});
    writeFileSync(join(out, name), archive);
    console.log("out/release/" + name, archive.length, "bytes");
    console.log("SHA256", sha256(archive));
  } else {
    if (git("status", "--porcelain").length) throw new Error("Commit the release first. Every asset is made from HEAD.");
    const commit = git("rev-parse", "--verify", "HEAD").toString().trim();
    const read = file => git("show", commit + ":" + file);
    const version = JSON.parse(read("package.json")).version, name = names(version);
    const port = JSON.parse(read("ports/raysynapse/vcpkg.json"))["version-semver"];
    if (!channel(version)) throw new Error(version + " is not an alpha, beta or stable version.");
    if (port !== version) throw new Error(`The vcpkg port has version ${port} and package.json has ${version}. Both must be equal.`);
    rmSync(out, {recursive: true, force: true});
    mkdirSync(out, {recursive: true});
    // Assemble the npm package again from this commit, with the WebAssembly modules that make npm compiled.
    const beside = join(dirname(build), "npm");
    execFileSync(process.execPath, [join(root, "packages/raysynapse/build.mjs"), "--native", join(beside, "native"), "--out", beside], {cwd: root, stdio: ["ignore", "ignore", "inherit"]});
    writeFileSync(join(out, name.npm), readFileSync(join(beside, name.npm)));
    const viewer = JSON.parse(read("packaging/viewer.json")), archive = web(build, version, read);
    if (viewer.version !== version || viewer.sha256 !== sha256(archive))
      throw new Error("packaging/viewer.json does not record this web archive. Its SHA-256 is " + sha256(archive) + ".");
    writeFileSync(join(out, name.web), archive);
    writeFileSync(join(out, name.source), source(commit));
    for (const script of ["archive.mjs", "examples.mjs"])
      execFileSync(process.execPath, [join(root, "packaging", script)], {cwd: root, stdio: "ignore"});
    const sums = [name.npm, name.sdk, name.source, name.vcpkg, name.web].map(file => sha256(readFileSync(join(out, file))) + "  " + file).join("\n") + "\n";
    writeFileSync(join(out, name.sums), sums);
    console.log(`Release ${name.tag} from ${commit}\nChannel ${channel(version)}: publish it ${name.prerelease ? "as a prerelease" : "as the latest release"}.\n${sums}`);
  }
}
