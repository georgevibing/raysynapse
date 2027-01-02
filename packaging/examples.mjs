// Assembles two standalone C++ projects, cpu and device, from a tested Git commit. They need no renderer checkout.
import {execFileSync} from "node:child_process";
import {createHash} from "node:crypto";
import {mkdirSync, readFileSync, rmSync, writeFileSync} from "node:fs";
import {resolve} from "node:path";
import {names} from "./names.mjs";

process.chdir(resolve(import.meta.dirname, ".."));
const git = (...args) => execFileSync("git", args, {encoding: "utf8"}).trimEnd();
const pin = git("rev-parse", "--verify", "HEAD");
const read = file => git("show", pin + ":" + file);
const port = JSON.parse(read("ports/raysynapse/vcpkg.json"));
const version = port["version-semver"];
const entry = JSON.parse(read("versions/r-/raysynapse.json")).versions[0];
if (version !== entry["version-semver"] || entry["git-tree"] !== git("rev-parse", pin + ":ports/raysynapse"))
  throw new Error("The registry must point to the tested port before making examples.");
const dir = resolve("out/release");
const source = names(version).sdk;
const sha = (file, algorithm = "sha256") => createHash(algorithm).update(readFileSync(resolve(dir, file))).digest("hex");
if (!read("ports/raysynapse/portfile.cmake").includes("SHA512 " + sha(source, "sha512")))
  throw new Error("Run node packaging/archive.mjs and verify the source hash in the port.");
const archive = names(version).vcpkg;
const root = archive.slice(0, -4);
const folder = resolve(dir, root);
rmSync(folder, {recursive: true, force: true});
mkdirSync(folder);
function put(path, text) {
  const file = resolve(folder, path);
  mkdirSync(resolve(file, ".."), {recursive: true});
  writeFileSync(file, text + "\n");
}
const guide = read("docs/distribution.md");
const blocks = [...guide.matchAll(/```json\n([^]*?)\n```/g)].map(m => JSON.parse(m[1]));
const registry = blocks[1];
registry.registries[0].baseline = pin;
for (const project of ["cpu", "device"]) {
  const manifest = {...blocks[0]};
  if (project === "device") manifest.dependencies = [{name: "raysynapse", features: ["device"]}];
  put(project + "/vcpkg.json", JSON.stringify(manifest, null, 2));
  put(project + "/vcpkg-configuration.json", JSON.stringify(registry, null, 2));
  put(project + "/LICENSE", read("LICENSE"));
}
put("cpu/main.cpp", read("examples/first-frame/main.cpp"));
put("cpu/CMakeLists.txt", guide.match(/```cmake\n([^]*?)\n```/)[1]);
for (const path of ["CMakeLists.txt", "main.cpp", "web/index.html", "web/start.mjs", "preflight.test.mjs"])
  put("device/" + path, read("examples/installed/" + path));
put("README.md", [
  "# RaySynapse C++ SDK " + version,
  "",
  "Use CMake 3.28+, Ninja, C++23, Git and a bootstrapped vcpkg checkout. Set VCPKG_ROOT to its directory.",
  "From a Windows x64 developer PowerShell, enter either cpu or device and run",
  "",
  "```powershell",
  'cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"',
  "cmake --build build",
  "```",
  "",
  "In cpu run `./build/my-game.exe` and expect `Opaque draws: 1`.",
  "In device run `ctest --test-dir build -C Release -V` and open `build/frame.png`.",
  "For browser builds, prerequisites and recovery see the [install guide](https://github.com/georgevibing/raysynapse/blob/main/docs/distribution.md).",
  "",
  "Public SDK commit `" + pin + "`.",
].join("\n"));
execFileSync("cmake", ["-E", "tar", "cf", archive, "--format=zip", "--mtime=2000-01-01 00:00:00 UTC", root], {cwd: dir});
rmSync(folder, {recursive: true});
console.log("out/release/" + archive);
console.log("SHA256", sha(archive));
